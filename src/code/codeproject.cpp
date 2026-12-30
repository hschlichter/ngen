#include "codeproject.h"

#include "codediff.h"
#include "gitdiff.h"
#include "indexcache.h"

#include "jobsystem.h"
#include "log.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <unordered_map>

namespace {

using Clock = std::chrono::steady_clock;

auto msSince(Clock::time_point start) -> double {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// A file's stem: its path without the extension, so a header and its source are one file node.
auto stemOf(const std::string& path) -> std::string {
    auto slash = path.rfind('/');
    auto dot = path.rfind('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        return path;
    }
    return path.substr(0, dot);
}

auto folderOf(const std::string& path) -> std::string {
    auto slash = path.rfind('/');
    return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

auto baseName(const std::string& path) -> std::string {
    auto slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

auto readText(const std::string& root, const std::string& path) -> std::string {
    std::ifstream in(root + "/" + path, std::ios::binary | std::ios::ate);
    if (!in) {
        return {};
    }
    std::string text((size_t) in.tellg(), '\0');
    in.seekg(0);
    in.read(text.data(), (std::streamsize) text.size());
    text.resize((size_t) in.gcount());
    return text;
}

struct Unit {
    std::string target;
    std::string source;
    const std::vector<std::string>* arguments = nullptr;
};

// `keepSources`: keep the files' text in the model, for the treemap.
auto mergeModel(BuildModel build, std::vector<UnitResult>& results, IndexStats& stats, bool keepSources) -> std::shared_ptr<CodeModel> {
    auto model = std::make_shared<CodeModel>();
    auto& graph = model->graph;
    const auto& root = build.projectRoot;

    Node project;
    project.kind = NodeKind::Project;
    project.name = "ngen";
    project.fullName = "ngen";
    graph.addNode(project);

    // Targets.
    std::map<std::string, NodeId> targetNodes;
    std::map<std::string, NodeId> stemTargets;
    for (const auto& target : build.targets) {
        Node node;
        node.kind = NodeKind::Target;
        node.parent = rootNode;
        node.name = target.name;
        node.fullName = target.name;
        node.targetKind = target.kind;
        node.vendored = target.vendored;
        auto id = graph.addNode(node);
        targetNodes[target.name] = id;
        for (const auto& source : target.sources) {
            stemTargets.emplace(stemOf(source), id);
        }
    }

    // Files: every source a target compiles and every project file a unit read, grouped by stem.
    std::map<std::string, std::set<std::string>> stems;
    for (const auto& target : build.targets) {
        for (const auto& source : target.sources) {
            stems[stemOf(source)].insert(source);
        }
    }
    for (const auto& result : results) {
        for (const auto& file : result.files) {
            stems[stemOf(file)].insert(file);
        }
    }

    // A header with no source of its own belongs to the target that compiles the most sources in its folder; a folder no target compiles
    // anything in is a header group (the RHI's interface, the scene's plain types).
    std::map<std::string, std::map<std::string, uint32_t>> folderCounts;
    for (const auto& target : build.targets) {
        for (const auto& source : target.sources) {
            folderCounts[folderOf(source)][target.name]++;
        }
    }
    auto folderTarget = [&](const std::string& folder) -> std::optional<NodeId> {
        auto it = folderCounts.find(folder);
        if (it == folderCounts.end()) {
            return std::nullopt;
        }
        const std::string* best = nullptr;
        uint32_t bestCount = 0;
        for (const auto& [name, count] : it->second) {
            if (count > bestCount) {
                best = &name;
                bestCount = count;
            }
        }
        return targetNodes[*best];
    };
    std::map<std::string, NodeId> groupNodes;
    for (const auto& [stem, paths] : stems) {
        if (stemTargets.contains(stem) || folderTarget(folderOf(stem))) {
            continue;
        }
        auto folder = folderOf(stem);
        if (groupNodes.contains(folder)) {
            continue;
        }
        Node node;
        node.kind = NodeKind::HeaderGroup;
        node.parent = rootNode;
        node.name = folder;
        node.fullName = folder;
        groupNodes[folder] = graph.addNode(node);
    }

    std::unordered_map<std::string, NodeId> fileOfPath;
    for (const auto& [stem, paths] : stems) {
        Node node;
        node.kind = NodeKind::File;
        auto target = stemTargets.find(stem);
        auto inFolder = folderTarget(folderOf(stem));
        if (target != stemTargets.end()) {
            node.parent = target->second;
        } else if (inFolder) {
            node.parent = *inFolder;
        } else {
            node.parent = groupNodes[folderOf(stem)];
        }
        node.vendored = graph.node(node.parent).vendored;
        node.name = baseName(stem);
        node.fullName = stem;
        // Header before source.
        std::vector<std::string> ordered(paths.begin(), paths.end());
        std::ranges::sort(ordered, [](const std::string& a, const std::string& b) {
            bool headerA = a.ends_with(".h") || a.ends_with(".hpp");
            bool headerB = b.ends_with(".h") || b.ends_with(".hpp");
            if (headerA != headerB) {
                return headerA;
            }
            return a < b;
        });
        node.paths = ordered;
        for (const auto& path : ordered) {
            auto text = readText(root, path);
            node.lines += (uint32_t) std::ranges::count(text, '\n');
            if (keepSources) {
                stats.sourceBytes += text.size();
                model->sources.emplace(path, makeSourceText(std::move(text)));
            }
        }
        graph.editNode(node.parent).lines += node.lines;
        auto id = graph.addNode(node);
        for (const auto& path : ordered) {
            fileOfPath[path] = id;
        }
    }

    // A function defined in more than one place under one USR is one node per place: every program's `main` is `c:@F@main#I#**C#`. Each
    // unit's own definition is the one its references and flow mean; the key is the USR and the definition's path.
    std::map<std::string, std::set<std::string>> definitionPlaces;
    for (const auto& result : results) {
        for (const auto& symbol : result.symbols) {
            if (symbol.hasDefinition && symbol.kind == NodeKind::Function) {
                definitionPlaces[symbol.usr].insert(symbol.definitionPath);
            }
        }
    }
    std::vector<std::unordered_map<std::string, std::string>> unitKeys(results.size());
    for (size_t i = 0; i < results.size(); i++) {
        for (auto& symbol : results[i].symbols) {
            auto places = definitionPlaces.find(symbol.usr);
            if (!symbol.hasDefinition || places == definitionPlaces.end() || places->second.size() < 2) {
                continue;
            }
            auto key = symbol.usr + "\n" + symbol.definitionPath;
            unitKeys[i][symbol.usr] = key;
            symbol.usr = key;
        }
    }
    auto keyIn = [&](size_t unit, const std::string& usr) -> const std::string& {
        auto it = unitKeys[unit].find(usr);
        return it != unitKeys[unit].end() ? it->second : usr;
    };

    // Symbols, merged by USR: the first sighting, with the definition from whichever unit had it.
    std::map<std::string, IndexedSymbol> symbols;
    for (auto& result : results) {
        for (auto& symbol : result.symbols) {
            auto it = symbols.find(symbol.usr);
            if (it == symbols.end()) {
                symbols.emplace(symbol.usr, std::move(symbol));
                continue;
            }
            if (symbol.hasDefinition && !it->second.hasDefinition) {
                it->second.hasDefinition = true;
                it->second.definitionPath = symbol.definitionPath;
                it->second.definitionLine = symbol.definitionLine;
                it->second.definitionEndLine = symbol.definitionEndLine;
            }
        }
    }
    // A type lives where it is defined: its first declaration can be a forward declaration in another header (`class FrameGraph;`).
    for (auto& [usr, symbol] : symbols) {
        if (isType(symbol.kind) && symbol.hasDefinition) {
            symbol.declarationPath = symbol.definitionPath;
            symbol.declarationLine = symbol.definitionLine;
            symbol.declarationEndLine = symbol.definitionEndLine;
        }
    }
    struct Placed {
        const IndexedSymbol* symbol = nullptr;
        NodeId file = 0;
    };
    std::vector<Placed> placed;
    for (const auto& [usr, symbol] : symbols) {
        auto home = fileOfPath.find(symbol.declarationPath);
        if (home == fileOfPath.end()) {
            home = fileOfPath.find(symbol.definitionPath);
        }
        if (home == fileOfPath.end()) {
            continue;
        }
        placed.push_back(Placed{.symbol = &symbol, .file = home->second});
    }
    std::ranges::sort(placed, [&](const Placed& a, const Placed& b) {
        if (a.file != b.file) {
            return a.file < b.file;
        }
        if (a.symbol->declarationPath != b.symbol->declarationPath) {
            return a.symbol->declarationPath < b.symbol->declarationPath;
        }
        if (a.symbol->declarationLine != b.symbol->declarationLine) {
            return a.symbol->declarationLine < b.symbol->declarationLine;
        }
        return a.symbol->usr < b.symbol->usr;
    });
    std::unordered_map<std::string, NodeId> symbolNodes;
    auto firstSymbol = (NodeId) graph.nodeCount();
    for (size_t i = 0; i < placed.size(); i++) {
        symbolNodes[placed[i].symbol->usr] = firstSymbol + (NodeId) i;
    }
    for (const auto& entry : placed) {
        const auto& symbol = *entry.symbol;
        Node node;
        node.kind = symbol.kind;
        node.parent = entry.file;
        if (!symbol.parentUsr.empty()) {
            if (auto parent = symbolNodes.find(symbol.parentUsr); parent != symbolNodes.end()) {
                node.parent = parent->second;
            }
        }
        node.name = symbol.name;
        node.fullName = symbol.qualifiedName;
        node.usr = symbol.usr;
        // One of several definitions under one USR: named with its target, `main · ngen-view`, and keeping the USR clang gave it.
        if (auto newline = symbol.usr.find('\n'); newline != std::string::npos) {
            node.usr = symbol.usr.substr(0, newline);
            node.fullName += " · " + graph.node(graph.node(entry.file).parent).name;
        }
        node.vendored = graph.node(entry.file).vendored;
        node.declaration = SourceRange{
            .file = entry.file,
            .path = symbol.declarationPath,
            .beginLine = symbol.declarationLine,
            .endLine = symbol.declarationEndLine,
        };
        node.defined = symbol.hasDefinition;
        if (symbol.hasDefinition) {
            auto definitionFile = fileOfPath.find(symbol.definitionPath);
            node.definition = SourceRange{
                .file = definitionFile != fileOfPath.end() ? definitionFile->second : entry.file,
                .path = symbol.definitionPath,
                .beginLine = symbol.definitionLine,
                .endLine = symbol.definitionEndLine,
            };
        } else {
            node.definition = node.declaration;
        }
        node.lines = node.definition.endLine >= node.definition.beginLine ? node.definition.endLine - node.definition.beginLine + 1 : 1;
        graph.addNode(node);
    }

    // Links between targets.
    for (const auto& target : build.targets) {
        auto from = targetNodes[target.name];
        std::set<NodeId> seen;
        for (const auto& link : target.links) {
            auto to = targetNodes.find(link);
            if (to == targetNodes.end() || !seen.insert(to->second).second) {
                continue;
            }
            graph.addEdge(Edge{.from = from, .to = to->second, .kind = EdgeKind::Links, .site = 0});
        }
    }

    // Includes between files, and references and bases between symbols, each once.
    std::set<std::pair<NodeId, NodeId>> includes;
    std::set<std::tuple<NodeId, NodeId, NodeId, EdgeKind>> references;
    for (size_t unit = 0; unit < results.size(); unit++) {
        const auto& result = results[unit];
        for (const auto& include : result.includes) {
            auto from = fileOfPath.find(include.from);
            auto to = fileOfPath.find(include.to);
            if (from == fileOfPath.end() || to == fileOfPath.end() || from->second == to->second) {
                continue;
            }
            includes.emplace(from->second, to->second);
        }
        for (const auto& reference : result.references) {
            auto from = symbolNodes.find(keyIn(unit, reference.fromUsr));
            auto to = symbolNodes.find(keyIn(unit, reference.toUsr));
            if (from == symbolNodes.end() || to == symbolNodes.end() || from->second == to->second) {
                continue;
            }
            NodeId site = 0;
            if (reference.kind == EdgeKind::References) {
                auto file = fileOfPath.find(reference.sitePath);
                site = file != fileOfPath.end() ? file->second : 0;
            }
            references.emplace(from->second, to->second, site, reference.kind);
        }
        for (const auto& flow : result.flows) {
            auto function = symbolNodes.find(keyIn(unit, flow.functionUsr));
            if (function != symbolNodes.end()) {
                auto& node = graph.editNode(function->second);
                node.branches = flow.branches;
                node.nesting = flow.nesting;
            }
        }
    }
    for (const auto& [from, to] : includes) {
        graph.addEdge(Edge{.from = from, .to = to, .kind = EdgeKind::Includes, .site = 0});
    }
    for (const auto& [from, to, site, kind] : references) {
        graph.addEdge(Edge{.from = from, .to = to, .kind = kind, .site = site});
    }
    graph.finish();

    for (const auto& node : graph.allNodes()) {
        if (node.kind == NodeKind::Target) {
            stats.targets++;
            if (node.vendored) {
                stats.vendoredTargets++;
            }
        } else if (node.kind == NodeKind::HeaderGroup) {
            stats.headerGroups++;
        } else if (node.kind == NodeKind::File) {
            stats.files++;
        } else if (isSymbol(node.kind)) {
            stats.symbols++;
        }
    }
    // Overrides, and each function's flow from the first unit that walked its definition, resolved to nodes.
    auto nodeOf = [&](size_t unit, const std::string& usr) -> NodeId {
        if (usr.empty()) {
            return rootNode;
        }
        auto it = symbolNodes.find(keyIn(unit, usr));
        return it != symbolNodes.end() ? it->second : rootNode;
    };
    std::unordered_map<NodeId, std::vector<NodeId>> overriders;
    for (const auto& [key, symbol] : symbols) {
        auto method = symbolNodes.find(key);
        if (method == symbolNodes.end()) {
            continue;
        }
        for (const auto& base : symbol.overrides) {
            auto baseNode = symbolNodes.find(base);
            if (baseNode != symbolNodes.end()) {
                overriders[baseNode->second].push_back(method->second);
            }
        }
    }
    for (auto& [base, methods] : overriders) {
        std::ranges::sort(methods);
        auto [first, last] = std::ranges::unique(methods);
        methods.erase(first, last);
    }
    std::vector<FunctionFlow> flows;
    std::set<NodeId> flowsSeen;
    for (size_t unit = 0; unit < results.size(); unit++) {
        for (const auto& indexed : results[unit].flows) {
            auto function = nodeOf(unit, indexed.functionUsr);
            if (function == rootNode || !flowsSeen.insert(function).second) {
                continue;
            }
            FunctionFlow flow;
            flow.function = function;
            flow.path = indexed.path;
            flow.steps.reserve(indexed.items.size());
            for (const auto& item : indexed.items) {
                FlowStep step;
                step.kind = item.kind;
                step.parent = item.parent;
                step.line = item.line;
                step.endLine = item.endLine;
                step.callee = nodeOf(unit, item.calleeUsr);
                step.text = item.text;
                step.comment = item.comment;
                step.isVirtual = item.isVirtual;
                step.condition = item.condition;
                step.receiver = nodeOf(unit, item.receiverUsr);
                flow.steps.push_back(std::move(step));
            }
            for (const auto& access : indexed.accesses) {
                auto field = nodeOf(unit, access.fieldUsr);
                if (field == rootNode) {
                    continue;
                }
                FieldUse use;
                use.field = field;
                use.kind = access.kind;
                use.line = access.line;
                use.atomic = access.atomic;
                for (const auto& lock : access.locks) {
                    auto lockNode = nodeOf(unit, lock);
                    if (lockNode != rootNode) {
                        use.locks.push_back(lockNode);
                    }
                }
                std::ranges::sort(use.locks);
                flow.uses.push_back(std::move(use));
            }
            flows.push_back(std::move(flow));
        }
    }
    auto flowStart = Clock::now();
    model->flow = buildFlowModel(graph, std::move(flows), std::move(overriders));
    stats.flowMs = msSince(flowStart);
    stats.flows = (uint32_t) model->flow.flows.size();
    stats.calls = model->flow.calls;
    stats.threadStarts = model->flow.threadStarts;
    stats.programs = (uint32_t) model->flow.programs.size();
    stats.handOffs = model->flow.handOffs;

    stats.links = (uint32_t) graph.edgeCount(EdgeKind::Links);
    stats.includes = (uint32_t) graph.edgeCount(EdgeKind::Includes);
    stats.references = (uint32_t) graph.edgeCount(EdgeKind::References);
    stats.inherits = (uint32_t) graph.edgeCount(EdgeKind::Inherits);
    model->build = std::move(build);
    return model;
}

} // namespace

auto buildCodeModel(const IndexOptions& options, std::atomic<uint32_t>* unitsDone, std::atomic<uint32_t>* unitsTotal)
    -> std::expected<std::shared_ptr<const CodeModel>, std::string> {
    auto start = Clock::now();
    IndexStats stats;
    stats.libclang = libclangVersion();

    auto build = options.targetsFile.empty() ? importBuild(options.platform, options.config, options.root) : importBuildFile(options.targetsFile);
    stats.buildModelFrom = options.targetsFile.empty() ? "build" : "file";
    if (!build && !options.root.empty() && options.fallbackBuild != nullptr) {
        LOG_EVENT("Code", "CodeBuildModelRebased", options.root)
            .text(std::format("{} cannot describe its targets ({}); its build model is the working directory's", options.root, build.error().substr(0, 200)));
        build = rebaseBuildModel(*options.fallbackBuild, options.root, options.fallbackExtraSources);
        stats.buildModelFrom = "head";
    }
    if (build && !options.linkedFolders.empty() && options.fallbackBuild != nullptr) {
        for (auto& target : build->targets) {
            auto other = std::ranges::find_if(options.fallbackBuild->targets, [&target](const BuildTarget& each) {
                return each.name == target.name;
            });
            if (other == options.fallbackBuild->targets.end()) {
                continue;
            }
            for (const auto& source : other->sources) {
                bool linked = std::ranges::any_of(options.linkedFolders, [&source](const std::string& folder) {
                    return source.starts_with(folder + "/");
                });
                if (!linked || std::ranges::find(target.sources, source) != target.sources.end()) {
                    continue;
                }
                target.sources.push_back(source);
                if (auto arguments = other->compile.find(source); arguments != other->compile.end()) {
                    target.compile[source] = arguments->second;
                }
            }
            target.vendored = other->vendored;
        }
    }
    if (!build) {
        LOG_ERROR("Code", "CodeIndexFailed", options.platform + "/" + options.config).text(std::format("code index failed: {}", build.error()));
        return std::unexpected(build.error());
    }
    stats.importMs = msSince(start);
    stats.variant = build->variant;
    stats.projectRoot = build->projectRoot;

    std::vector<Unit> units;
    std::set<std::string> sourcesSeen;
    for (const auto& target : build->targets) {
        if (target.vendored) {
            continue;
        }
        for (const auto& [source, arguments] : target.compile) {
            if (!options.only.empty() && source.find(options.only) == std::string::npos) {
                continue;
            }
            if (!sourcesSeen.insert(source).second) {
                continue;
            }
            units.push_back(Unit{.target = target.name, .source = source, .arguments = &arguments});
        }
    }
    stats.units = (uint32_t) units.size();
    if (unitsTotal != nullptr) {
        unitsTotal->store(stats.units);
    }
    if (unitsDone != nullptr) {
        unitsDone->store(0);
    }
    LOG_EVENT("Code", "CodeIndexStarted", build->variant)
        .text(std::format("code index started: {} units of {} targets, {}, on {} workers", units.size(), build->targets.size(), stats.libclang, JobSystem::workerCount()))
        .field("units", (uint64_t) units.size())
        .field("workers", JobSystem::workerCount());

    // One background job per unit: the cache's entry when it is current, else a parse, stored for the next index. This thread is not a
    // frame, so it waits by polling the fences.
    // Every unit has arguments, the compiler first (parseBuildModel drops a unit with none).
    std::string compiler = units.empty() || units.front().arguments->empty() ? std::string() : resolveOnPath(units.front().arguments->front());
    std::optional<IndexCache> cache;
    if (!options.cacheFolder.empty()) {
        auto variantFolder = build->variant;
        std::ranges::replace(variantFolder, '/', '-');
        auto seed = options.cacheSeed.empty() ? std::filesystem::path() : std::filesystem::path(options.cacheSeed) / variantFolder;
        cache.emplace(std::filesystem::path(options.cacheFolder) / variantFolder, seed, build->projectRoot, compiler, stats.libclang);
        stats.cacheFolder = cache->folder().string();
    }
    auto parseStart = Clock::now();
    std::vector<UnitResult> results(units.size());
    std::vector<uint8_t> fromCache(units.size(), 0);
    std::vector<JobFence> fences;
    fences.reserve(units.size());
    const auto root = build->projectRoot;
    IndexCache* unitCache = cache ? &*cache : nullptr;
    bool fresh = options.fresh;
    for (size_t i = 0; i < units.size(); i++) {
        fences.push_back(JobSystem::submit(
            [&units, &results, &fromCache, &root, &compiler, unitCache, fresh, i, unitsDone] {
                std::optional<UnitResult> cached;
                if (unitCache != nullptr && !fresh) {
                    cached = unitCache->load(units[i].source, *units[i].arguments);
                }
                if (cached) {
                    results[i] = std::move(*cached);
                    fromCache[i] = 1;
                } else {
                    results[i] = indexUnit(root, units[i].target, units[i].source, *units[i].arguments, compiler);
                    if (unitCache != nullptr) {
                        unitCache->store(results[i], *units[i].arguments);
                    }
                }
                if (unitsDone != nullptr) {
                    unitsDone->fetch_add(1);
                }
            },
            "IndexUnit",
            JobKind::Background));
    }
    for (const auto& fence : fences) {
        while (!fence.ready()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    stats.parseMs = msSince(parseStart);
    stats.unitsFromCache = (uint32_t) std::ranges::count(fromCache, 1);
    stats.unitsParsed = stats.units - stats.unitsFromCache;
    for (size_t i = 0; i < units.size(); i++) {
        if (fromCache[i] == 0) {
            stats.parsedSources.push_back(units[i].source);
        }
    }
    std::ranges::sort(stats.parsedSources);
    if (cache) {
        stats.unitsFromSeed = cache->seedHits();
        stats.cacheStale = cache->stale();
        stats.cacheBytesRead = cache->bytesRead();
        stats.cacheBytesWritten = cache->bytesWritten();
    }
    for (const auto& result : results) {
        stats.parseCpuMs += result.ms;
        if (result.errors > 0) {
            stats.unitsWithErrors++;
            stats.failures.push_back(UnitFailure{.source = result.source, .errors = result.errors, .firstError = result.firstError});
            LOG_WARNING("Code", "CodeUnitFailed", result.source)
                .text(std::format("{}: {} errors, the first: {}", result.source, result.errors, result.firstError))
                .field("errors", result.errors);
        }
    }

    auto mergeStart = Clock::now();
    auto model = mergeModel(std::move(*build), results, stats, options.layout);
    stats.mergeMs = msSince(mergeStart);

    auto layoutStart = Clock::now();
    if (options.layout) {
        model->layout = layoutGraph(model->graph, LayoutRules{});
    }
    stats.layoutMs = msSince(layoutStart);
    auto treemapStart = Clock::now();
    if (options.layout) {
        model->treemap = layoutTreemap(model->graph, model->sources, TreemapRules{});
        model->treemapWithVendored = layoutTreemap(model->graph, model->sources, TreemapRules{.vendored = true});
    }
    stats.treemapMs = msSince(treemapStart);
    auto historyStart = Clock::now();
    if (options.layout) {
        if (auto history = readFileHistory(churnDays)) {
            model->history = std::move(*history);
        } else {
            model->historyError = history.error();
            LOG_WARNING("Code", "CodeHistoryFailed", stats.variant).text(std::format("no git history for the treemap's churn: {}", history.error()));
        }
    }
    stats.historyMs = msSince(historyStart);
    stats.rows = model->layout.rows;
    stats.edgesDrawnByDefault = (uint32_t) std::ranges::count_if(model->layout.edges, [](const LayoutEdge& edge) {
        return edge.drawnByDefault;
    });
    model->stats = stats;

    LOG_EVENT("Code", "CodeIndexFinished", stats.variant)
        .text(std::format("code index finished: {} targets, {} files, {} symbols; {} includes, {} references; {} units ({} from the cache, {} "
                          "parsed) in {:.0f} ms ({:.0f} ms of work), {} with errors",
                          stats.targets,
                          stats.files,
                          stats.symbols,
                          stats.includes,
                          stats.references,
                          stats.units,
                          stats.unitsFromCache,
                          stats.unitsParsed,
                          stats.parseMs,
                          stats.parseCpuMs,
                          stats.unitsWithErrors))
        .field("targets", stats.targets)
        .field("files", stats.files)
        .field("symbols", stats.symbols)
        .field("units", stats.units)
        .field("units_with_errors", stats.unitsWithErrors)
        .field("units_from_cache", stats.unitsFromCache)
        .field("units_parsed", stats.unitsParsed)
        .field("ms", stats.parseMs)
        .field("flows", stats.flows)
        .field("calls", stats.calls)
        .field("thread_starts", stats.threadStarts)
        .field("handoffs", stats.handOffs);
    LOG_EVENT("Code", "CodeFlowFinished", stats.variant)
        .text(std::format("code flow: {} functions with a flow, {} calls, {} thread starts; {} programs with threads, {} hand-offs, in {:.0f} ms",
                          stats.flows,
                          stats.calls,
                          stats.threadStarts,
                          stats.programs,
                          stats.handOffs,
                          stats.flowMs))
        .field("flows", stats.flows)
        .field("handoffs", stats.handOffs)
        .field("ms", stats.flowMs);
    if (options.layout) {
        LOG_EVENT("Code", "CodeLayoutFinished", stats.variant)
            .text(std::format("code layout: {} boxes in {} rows, {} chips, {} of {} links drawn by default, in {:.0f} ms", model->layout.boxes.size(), stats.rows, model->layout.chips.size(), stats.edgesDrawnByDefault, model->layout.edges.size(), stats.layoutMs))
            .field("boxes", (uint64_t) model->layout.boxes.size())
            .field("rows", stats.rows)
            .field("ms", stats.layoutMs);
        const auto& treemap = model->treemap;
        LOG_EVENT("Code", "CodeTreemapFinished", stats.variant)
            .text(std::format("code treemap: {} groups, {} tiles, {} rows of text at scale {:.2f}, in {:.0f} ms", treemap.groups.size(), treemap.tiles.size(), treemap.rows, treemap.medianTextScale, stats.treemapMs))
            .field("groups", (uint64_t) treemap.groups.size())
            .field("tiles", (uint64_t) treemap.tiles.size())
            .field("rows", treemap.rows)
            .field("text_scale", (double) treemap.medianTextScale)
            .field("ms", stats.treemapMs);
    }
    return std::shared_ptr<const CodeModel>(std::move(model));
}

auto diffStageName(DiffStage stage) -> std::string_view {
    switch (stage) {
        case DiffStage::Idle:
            return "idle";
        case DiffStage::Preparing:
            return "preparing";
        case DiffStage::Indexing:
            return "indexing";
        case DiffStage::Comparing:
            return "comparing";
    }
    return "idle";
}

auto buildChangeSet(const IndexOptions& options, std::shared_ptr<const CodeModel> head, const std::string& asked, BaseCache& cache, std::atomic<uint8_t>* stage, std::atomic<uint32_t>* unitsDone, std::atomic<uint32_t>* unitsTotal)
    -> std::expected<std::shared_ptr<const ChangeSet>, std::string> {
    auto setStage = [stage](DiffStage value) {
        if (stage != nullptr) {
            stage->store((uint8_t) value);
        }
    };
    auto fail = [&](const std::string& why) -> std::unexpected<std::string> {
        setStage(DiffStage::Idle);
        LOG_ERROR("Code", "CodeDiffFailed", asked).text(std::format("changes against {} failed: {}", asked, why));
        return std::unexpected(why);
    };
    LOG_EVENT("Code", "CodeDiffStarted", asked).text(std::format("changes against {}", asked));
    setStage(DiffStage::Preparing);
    auto resolved = resolveBase(asked);
    if (!resolved) {
        return fail(resolved.error());
    }
    // The base folder sits next to the index cache's own: .ngen-code/base.
    auto folder = std::filesystem::path(options.cacheFolder.empty() ? ".ngen-code" : options.cacheFolder) / "base";
    auto lines = readLineDiff(resolved->revision);
    if (!lines) {
        return fail(lines.error());
    }
    if (cache.model == nullptr || cache.revision != resolved->revision) {
        auto tree = prepareBaseTree(folder, *resolved);
        if (!tree) {
            return fail(tree.error());
        }
        setStage(DiffStage::Indexing);
        IndexOptions baseOptions;
        baseOptions.platform = options.platform;
        baseOptions.config = options.config;
        baseOptions.only = options.only;
        baseOptions.root = tree->root.string();
        baseOptions.layout = false;
        baseOptions.fallbackBuild = &head->build;
        for (const auto& name : tree->linked) {
            baseOptions.linkedFolders.push_back("external/" + name);
        }
        for (const auto& name : tree->missing) {
            baseOptions.linkedFolders.push_back("external/" + name);
        }
        if (!options.cacheFolder.empty()) {
            baseOptions.cacheFolder = (folder / "cache").string();
            baseOptions.cacheSeed = options.cacheFolder;
        } else {
            baseOptions.cacheFolder.clear();
        }
        // A source deleted since the base: the base compiles it, the working directory's build no longer says how.
        for (const auto& file : *lines) {
            bool source = file.path.ends_with(".cpp") || file.path.ends_with(".c") || file.path.ends_with(".cc");
            if (file.deleted && source) {
                baseOptions.fallbackExtraSources.push_back(file.path);
            }
        }
        auto model = buildCodeModel(baseOptions, unitsDone, unitsTotal);
        if (!model) {
            return fail(model.error());
        }
        cache.revision = tree->revision;
        cache.model = *model;
        cache.tree = *tree;
    } else {
        cache.tree.asked = resolved->asked;
        cache.tree.label = resolved->label;
    }
    setStage(DiffStage::Comparing);
    auto changes = std::make_shared<ChangeSet>(compareModels(cache.model, head, std::move(*lines), cache.tree));
    setStage(DiffStage::Idle);
    uint32_t added = 0;
    uint32_t changed = 0;
    for (const auto& [id, change] : changes->changed) {
        added += change.change == Change::Added ? 1 : 0;
        changed += change.change == Change::Changed ? 1 : 0;
    }
    const auto& stats = cache.model->stats;
    LOG_EVENT("Code", "CodeDiffFinished", asked)
        .text(std::format("changes against {} ({}): {} files, {} nodes added, {} changed, {} removed, {} edges, {} flows; the base's {} units: {} from its cache, {} "
                          "from the working directory's, {} parsed; compared in {:.0f} ms",
                          changes->tree.revision.substr(0, 10),
                          changes->tree.label,
                          changes->lines.size(),
                          added,
                          changed,
                          changes->removed.size(),
                          changes->edges.size(),
                          changes->flows.size(),
                          stats.units,
                          stats.unitsFromCache - stats.unitsFromSeed,
                          stats.unitsFromSeed,
                          stats.unitsParsed,
                          changes->compareMs))
        .field("files", (uint64_t) changes->lines.size())
        .field("added", added)
        .field("changed", changed)
        .field("removed", (uint64_t) changes->removed.size())
        .field("edges", (uint64_t) changes->edges.size())
        .field("flows", (uint64_t) changes->flows.size())
        .field("base_units_parsed", stats.unitsParsed)
        .field("base_units_from_seed", stats.unitsFromSeed);
    return std::shared_ptr<const ChangeSet>(std::move(changes));
}

CodeProject::CodeProject(IndexOptions options) : indexOptions(std::move(options)) {
}

CodeProject::~CodeProject() {
    if (worker.joinable()) {
        worker.join();
    }
    if (diffWorker.joinable()) {
        diffWorker.join();
    }
}

auto CodeProject::setBase(const std::string& asked) -> void {
    wantedBase = asked;
    changesError.clear();
    failedBase.clear();
    failedHead = nullptr;
    startDiff();
}

auto CodeProject::clearBase() -> void {
    wantedBase.clear();
    currentChanges = nullptr;
    changesError.clear();
}

auto CodeProject::changes() const -> std::shared_ptr<const ChangeSet> {
    if (currentChanges == nullptr || currentChanges->head != current || currentChanges->tree.asked != wantedBase) {
        return nullptr;
    }
    return currentChanges;
}

auto CodeProject::startDiff() -> void {
    if (wantedBase.empty() || current == nullptr || diffRunning.load()) {
        return;
    }
    if (currentChanges != nullptr && currentChanges->head == current && currentChanges->tree.asked == wantedBase) {
        return;
    }
    if (failedBase == wantedBase && failedHead == current) {
        return;
    }
    if (diffWorker.joinable()) {
        diffWorker.join();
    }
    diffRunning = true;
    diffAsked = wantedBase;
    diffHead = current;
    diffWorker = std::jthread([this, asked = wantedBase, head = current] {
        auto made = buildChangeSet(indexOptions, head, asked, baseCache, &stage, &baseDone, &baseTotal);
        std::lock_guard lock(diffMutex);
        diffResult = std::move(made);
        diffReady = true;
        diffRunning = false;
    });
}

auto CodeProject::reindex(bool fresh) -> void {
    if (running.load()) {
        return;
    }
    if (worker.joinable()) {
        worker.join();
    }
    running = true;
    worker = std::jthread([this, fresh] {
        auto options = indexOptions;
        options.fresh = options.fresh || fresh;
        auto made = buildCodeModel(options, &done, &total);
        std::lock_guard lock(resultMutex);
        result = std::move(made);
        resultReady = true;
        running = false;
    });
}

auto CodeProject::poll() -> bool {
    {
        std::lock_guard lock(diffMutex);
        if (diffReady) {
            diffReady = false;
            if (diffResult) {
                currentChanges = *diffResult;
                changesError.clear();
            } else {
                // A failure for a base asked for before the one wanted now is not this base's.
                if (diffAsked == wantedBase) {
                    changesError = diffResult.error();
                }
                failedBase = diffAsked;
                failedHead = diffHead;
            }
        }
    }
    startDiff();
    std::lock_guard lock(resultMutex);
    if (!resultReady) {
        return false;
    }
    resultReady = false;
    if (!result) {
        error = result.error();
        return false;
    }
    error.clear();
    current = *result;
    startDiff();
    return true;
}
