// ngen-worldcheck: composes a scene's World from its packs, fetched from this variant's asset server, and prints its fingerprint
// (src/world/fingerprint.h), to compare with ngen-usdcheck's for the same scene.
//
//   ngen-worldcheck [--lod <root path>=<level>]... [--variant <prim path>:<set>=<variant>]... [--load <path>]... [--load-only <path>]...
//                   [--unload <path>]... [--unloaded] [--transforms] [--instancing] [--instancers] [--lod-heuristics] [--lod-authoring]
//                   [--replace <id>=<other id>]... [--swap <id>=<other id>]... [--output <file>] <scene id>
//
// --lod sets a LOD root's desired level before composing (the path with instances expanded); --variant sets a session variant selection;
// --load, --load-only and --unload add load rules (All, Only, None) and --unloaded opens with no payload loaded, as ngen-usdcheck's do; --transforms adds world matrices;
// --instancing prints instance and prototype counts instead of the fingerprint; --instancers prints every PointInstancer's points instead
// (fingerprintPointLine); --lod-heuristics prints every LOD root's heuristics instead (fingerprintHeuristicLine); --lod-authoring prints,
// for every LOD root reached, what of the streaming authoring contract doesn't hold (checkLodAuthoring, against the LOD root nearest above
// it), a line per finding: the root, the rule, the boundary, the heuristic and the values. Only what the composition reaches is checked:
// --lod a root to its finer levels to reach the roots in them. --replace composes with the other asset's layer pack in place of the id's from the
// start; --swap composes with the id's own, then adds the other's as the id's, as a repack does, and composes again: the two print the same
// when composing after a changed pack keeps only what the change doesn't reach. A summary and what couldn't compose go to stderr.
// Exit codes: 0 composed, 1 the server or the scene's root failed, 3 usage.

#include "assetclient.h"
#include "fingerprint.h"
#include "profile.h"
#include "worldcomposer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <print>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

auto usage() -> int {
    std::println(stderr, "usage: ngen-worldcheck [--lod <root path>=<level>]... [--variant <prim path>:<set>=<variant>]... [--load <path>]... [--load-only <path>]... [--unload <path>]... [--unloaded] [--transforms] [--instancing] [--instancers] [--lod-heuristics] [--lod-authoring] [--replace <id>=<other id>]... [--swap <id>=<other id>]... [--output <file>] <scene id>");
    return 3;
}

// Instances as USD's default traversal finds them on the stage: active, defined, concrete and loaded prims, not inside other instances.
auto countInstances(const World& world) -> size_t {
    size_t count = 0;
    std::vector<std::pair<const WorldContent*, PrimId>> pending = {{&world.stage, 0}};
    while (!pending.empty()) {
        auto [content, id] = pending.back();
        pending.pop_back();
        const auto& prim = content->prims[id];
        if (id != 0 || content != &world.stage) {
            if (!prim.active || !prim.defined || prim.abstract) {
                continue;
            }
            if (auto payload = content->payloads.find(id); payload != content->payloads.end() && !payload->second.loaded) {
                continue;
            }
            if (prim.prototype >= 0) {
                count++;
                continue;
            }
        }
        for (PrimId child : prim.children) {
            // A LOD level is its content's root, the level prim with everything under it.
            if (auto level = content->prims[child].linkedContent; level >= 0) {
                pending.emplace_back(&world.contents[(size_t) level], 0);
                continue;
            }
            pending.emplace_back(content, child);
        }
    }
    return count;
}

} // namespace

auto main(int argc, char** argv) -> int {
    // A short-lived tool: Tracy only when NGEN_TRACY=1 asks (its start-up alone takes 200 ms).
    profile::startTracyIfAsked();
    profile::registerThread("Main");
    bool transforms = false;
    bool instancing = false;
    bool instancers = false;
    bool heuristics = false;
    bool authoring = false;
    std::string output;
    std::string scene;
    std::vector<std::pair<std::string, uint32_t>> levels;
    std::vector<std::array<std::string, 3>> variants; // prim path, set, variant
    std::vector<std::pair<std::string, LoadRule>> rules;
    bool unloaded = false;
    std::vector<std::pair<std::string, std::string>> replaced;
    std::vector<std::pair<std::string, std::string>> swapped;
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--transforms") {
            transforms = true;
        } else if (arg == "--instancing") {
            instancing = true;
        } else if (arg == "--instancers") {
            instancers = true;
        } else if (arg == "--lod-heuristics") {
            heuristics = true;
        } else if (arg == "--lod-authoring") {
            authoring = true;
        } else if (arg == "--output" && i + 1 < argc) {
            output = argv[++i];
        } else if (arg == "--lod" && i + 1 < argc) {
            std::string value = argv[++i];
            auto equals = value.rfind('=');
            if (equals == std::string::npos) {
                return usage();
            }
            levels.emplace_back(value.substr(0, equals), (uint32_t) std::stoul(value.substr(equals + 1)));
        } else if (arg == "--variant" && i + 1 < argc) {
            std::string value = argv[++i];
            auto colon = value.rfind(':');
            auto equals = value.rfind('=');
            if (colon == std::string::npos || equals == std::string::npos || equals < colon) {
                return usage();
            }
            variants.push_back({value.substr(0, colon), value.substr(colon + 1, equals - colon - 1), value.substr(equals + 1)});
        } else if (arg == "--load" && i + 1 < argc) {
            rules.emplace_back(argv[++i], LoadRule::All);
        } else if (arg == "--load-only" && i + 1 < argc) {
            rules.emplace_back(argv[++i], LoadRule::Only);
        } else if (arg == "--unload" && i + 1 < argc) {
            rules.emplace_back(argv[++i], LoadRule::None);
        } else if (arg == "--unloaded") {
            unloaded = true;
        } else if ((arg == "--replace" || arg == "--swap") && i + 1 < argc) {
            std::string value = argv[++i];
            auto equals = value.find('=');
            if (equals == std::string::npos) {
                return usage();
            }
            (arg == "--replace" ? replaced : swapped).emplace_back(value.substr(0, equals), value.substr(equals + 1));
        } else if (arg.starts_with("--") || !scene.empty()) {
            return usage();
        } else {
            scene = arg;
        }
    }
    if (scene.empty()) {
        return usage();
    }

    // The variant is the folder the binary is in, _out/<platform>/<config>/, as for ngen-view.
    std::error_code ec;
    auto bin = std::filesystem::canonical("/proc/self/exe", ec).parent_path();
    auto variant = bin.parent_path().filename().string() + "/" + bin.filename().string();
    AssetClient client;
    if (auto connected = client.connect(variant, "ngen-worldcheck"); !connected) {
        std::println(stderr, "ngen-worldcheck: {}", connected.error());
        return 1;
    }

    auto started = std::chrono::steady_clock::now();
    WorldComposer composer(scene);
    for (const auto& [path, level] : levels) {
        composer.setLodLevel(path, level);
    }
    for (const auto& [path, set, variant] : variants) {
        composer.setVariantSelection(path, set, variant);
    }
    for (const auto& [path, rule] : rules) {
        composer.setLoadRule(path, rule);
    }
    if (unloaded) {
        composer.setLoadPolicy(LoadPolicy::LoadNone);
    }
    std::set<std::string> requested;
    size_t packs = 0;
    size_t failed = 0;
    // The asset fetched for an id: the other one --replace names, else the id's own.
    auto sourceOf = [&replaced](const std::string& id) {
        auto found = std::ranges::find_if(replaced, [&id](const auto& pair) { return pair.first == id; });
        return found == replaced.end() ? id : found->second;
    };
    // Composes until nothing more is needed; false when the scene itself failed. `report`: the first compose's stats go to stderr.
    auto composeAll = [&](bool report) -> bool {
        for (;;) {
            std::vector<std::string> fresh;
            auto needed = composer.compose();
            if (std::exchange(report, false)) {
                const auto& stats = composer.stats();
                std::println(stderr, "ngen-worldcheck: after the swap, {} contents released{}, {} levels and {} prototypes composed again, {} held", stats.invalidated, stats.allDropped ? " (every one: a layer's own fields changed)" : "", stats.levelsComposed, stats.prototypesComposed, stats.levelsHeld + stats.prototypesHeld);
            }
            for (const auto& id : needed) {
                if (requested.insert(id).second) {
                    fresh.push_back(id);
                }
            }
            if (fresh.empty()) {
                return true;
            }
            std::vector<std::string> sources;
            for (const auto& id : fresh) {
                sources.push_back(sourceOf(id));
            }
            client.request(sources);
            client.wait(sources);
            for (const auto& id : fresh) {
                auto source = sourceOf(id);
                auto asset = client.take(source);
                if (!asset) {
                    failed++;
                    std::println(stderr, "ngen-worldcheck: {} failed", source);
                    for (const auto& line : client.errors(source)) {
                        std::println(stderr, "  {}", line);
                    }
                    composer.markFailed(id);
                    if (id == scene) {
                        return false;
                    }
                    continue;
                }
                packs++;
                if (auto error = composer.addPack(id, asset->bytes)) {
                    failed++;
                    std::println(stderr, "ngen-worldcheck: {}", *error);
                }
            }
        }
    };
    if (!composeAll(false)) {
        return 1;
    }
    if (!swapped.empty()) {
        std::vector<std::string> sources;
        for (const auto& [id, other] : swapped) {
            sources.push_back(other);
        }
        client.request(sources);
        client.wait(sources);
        for (const auto& [id, other] : swapped) {
            auto asset = client.take(other);
            if (!asset) {
                std::println(stderr, "ngen-worldcheck: {} failed", other);
                return 1;
            }
            if (auto error = composer.addPack(id, asset->bytes)) {
                std::println(stderr, "ngen-worldcheck: {}", *error);
                return 1;
            }
        }
        if (!composeAll(true)) {
            return 1;
        }
    }
    auto composed = std::chrono::steady_clock::now();
    const World& world = composer.world();
    for (const auto& message : composer.messages()) {
        std::println(stderr, "ngen-worldcheck: {}", message);
    }

    std::vector<std::string> lines;
    if (heuristics) {
        world.visit([&](const VisitedPrim& visited) {
            auto found = visited.content->lodRoots.find(visited.id);
            if (found == visited.content->lodRoots.end()) {
                return true;
            }
            const auto& root = found->second;
            for (size_t i = 0; i < root.heuristics.size(); i++) {
                const auto& heuristic = root.heuristics[i];
                std::vector<double> bounds;
                auto add = [&](const glm::vec3& v) {
                    bounds.push_back(v.x);
                    bounds.push_back(v.y);
                    bounds.push_back(v.z);
                };
                if (heuristic.kind == LodHeuristicKind::Distance) {
                    add(heuristic.center);
                    if (heuristic.box) {
                        add((*heuristic.box)[0]);
                        add((*heuristic.box)[1]);
                    }
                } else if (heuristic.kind == LodHeuristicKind::ScreenSize) {
                    add(heuristic.extent[0]);
                    add(heuristic.extent[1]);
                }
                std::vector<double> thresholds(heuristic.thresholds.begin(), heuristic.thresholds.end());
                std::vector<double> blends(heuristic.blendThresholds.begin(), heuristic.blendThresholds.end());
                std::vector<double> unloads(heuristic.unloadThresholds.begin(), heuristic.unloadThresholds.end());
                lines.push_back(fingerprintHeuristicLine(visited.path, i, heuristic.type, heuristic.domain, thresholds, blends, unloads, bounds));
            }
            return true;
        });
        std::ranges::sort(lines);
    } else if (authoring) {
        // Visited parents first: the roots above a path, by path, for the nesting rules.
        std::map<std::string, const LodRoot*> roots;
        world.visit([&](const VisitedPrim& visited) {
            auto found = visited.content->lodRoots.find(visited.id);
            if (found != visited.content->lodRoots.end()) {
                roots[visited.path] = &found->second;
            }
            return true;
        });
        size_t findings = 0;
        for (const auto& [path, root] : roots) {
            const std::vector<LodHeuristic>* parent = nullptr;
            for (auto slash = path.rfind('/'); slash != std::string::npos && slash > 0 && parent == nullptr; slash = path.rfind('/', slash - 1)) {
                if (auto above = roots.find(path.substr(0, slash)); above != roots.end()) {
                    parent = &above->second->heuristics;
                }
            }
            for (const auto& finding : checkLodAuthoring(root->heuristics, (uint32_t) root->levels.size(), parent)) {
                lines.push_back(std::format("{}\t{}\t{}\t{}\t{}", path, finding.rule, finding.boundary, finding.heuristic, finding.detail));
                findings++;
            }
        }
        std::println(stderr, "ngen-worldcheck: {} LOD roots checked, {} authoring findings", roots.size(), findings);
    } else if (instancing) {
        lines.push_back(std::format("instances\t{}", countInstances(world)));
        lines.push_back(std::format("prototypes\t{}", world.prototypeCount()));
    } else if (instancers) {
        world.visit([&](const VisitedPrim& visited) {
            auto found = visited.content->pointInstancers.find(visited.id);
            if (found == visited.content->pointInstancers.end()) {
                return true;
            }
            const auto& data = found->second;
            auto instancerPath = visited.content->path(visited.id);
            for (size_t i = 0; i < data.protoIndices.size(); i++) {
                std::string prototype;
                if (data.protoIndices[i] < data.prototypes.size() && data.prototypes[data.protoIndices[i]] != noPrim) {
                    // The prototype's full path: the instancer's, then the prototype's below it in their content.
                    auto inContent = visited.content->path(data.prototypes[data.protoIndices[i]]);
                    prototype = inContent.starts_with(instancerPath) ? visited.path + inContent.substr(instancerPath.size()) : inContent;
                }
                glm::dmat4 world = visited.worldTransform * data.transforms[i];
                double matrix[16];
                for (int column = 0; column < 4; column++) {
                    for (int row = 0; row < 4; row++) {
                        matrix[(column * 4) + row] = world[column][row];
                    }
                }
                auto id = data.ids.empty() ? (int64_t) i : data.ids[i];
                lines.push_back(fingerprintPointLine(visited.path, id, prototype, data.visible[i] != 0, matrix));
            }
            return true;
        });
        std::ranges::sort(lines);
    } else {
        world.visit([&](const VisitedPrim& visited) {
            int64_t points = std::max<int64_t>(visited.prim->pointCount, 0);
            if (transforms) {
                double matrix[16];
                for (int i = 0; i < 4; i++) {
                    for (int j = 0; j < 4; j++) {
                        matrix[(i * 4) + j] = visited.worldTransform[i][j];
                    }
                }
                lines.push_back(fingerprintLine(visited.path, visited.prim->typeName, points, matrix));
            } else {
                lines.push_back(fingerprintLine(visited.path, visited.prim->typeName, points, nullptr));
            }
            return true;
        });
        std::ranges::sort(lines);
    }

    size_t meshes = 0;
    int64_t totalPoints = 0;
    world.visit([&](const VisitedPrim& visited) {
        if (visited.prim->typeName == "Mesh") {
            meshes++;
        }
        totalPoints += std::max<int64_t>(visited.prim->pointCount, 0);
        return true;
    });
    auto ms = [](auto from, auto to) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(to - from).count();
    };
    std::println(stderr,
                 "ngen-worldcheck: {}: {} packs ({} failed), {} prototypes, {} meshes, {} points; composed in {} ms",
                 scene,
                 packs,
                 failed,
                 world.prototypeCount(),
                 meshes,
                 totalPoints,
                 ms(started, composed));

    std::string text;
    for (const auto& line : lines) {
        text += line;
        text += '\n';
    }
    if (output.empty()) {
        std::print("{}", text);
        return 0;
    }
    std::ofstream out(output, std::ios::trunc);
    out << text;
    if (!out) {
        std::println(stderr, "ngen-worldcheck: cannot write {}", output);
        return 1;
    }
    return 0;
}
