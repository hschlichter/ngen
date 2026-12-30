#pragma once

#include "basetree.h"
#include "buildimport.h"
#include "clangindex.h"
#include "codeflow.h"
#include "codegraph.h"
#include "codelayout.h"
#include "githistory.h"
#include "sourcetext.h"
#include "treemaplayout.h"

#include <atomic>
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// The flow from the build to the canvas: the build's targets (`ngen-build --dump-targets`), every translation unit through libclang on the
// job system's workers, the results merged into one CodeGraph, and the graph laid out. A CodeModel is immutable once made; a new index
// makes a new one. See src/code/README.md.

struct UnitFailure {
    std::string source;
    uint32_t errors = 0;
    std::string firstError;
};

struct IndexStats {
    std::string variant;
    std::string projectRoot;
    std::string libclang;
    uint32_t targets = 0;
    uint32_t vendoredTargets = 0;
    uint32_t headerGroups = 0;
    uint32_t files = 0;
    uint32_t symbols = 0;
    uint32_t links = 0;
    uint32_t includes = 0;
    uint32_t references = 0;
    uint32_t inherits = 0;
    uint32_t units = 0;
    uint32_t unitsWithErrors = 0;
    // Units served by the index cache, and units libclang parsed: with no entry, a stale entry, or `fresh`.
    uint32_t unitsFromCache = 0;
    uint32_t unitsParsed = 0;
    // Of the units from the cache, those from the seed (another tree's cache), and the sources libclang parsed.
    uint32_t unitsFromSeed = 0;
    std::vector<std::string> parsedSources;
    // Where the build model came from: "build" (the tree's own --dump-targets), "file" (--targets) or "head" (the working directory's,
    // for a tree whose build cannot describe its targets).
    std::string buildModelFrom;
    uint32_t cacheStale = 0;
    uint64_t cacheBytesRead = 0;
    uint64_t cacheBytesWritten = 0;
    std::string cacheFolder;
    std::vector<UnitFailure> failures;
    double importMs = 0.0;
    // Wall time of all units, and the sum of each unit's own time: its parse, or its load from the cache.
    double parseMs = 0.0;
    double parseCpuMs = 0.0;
    double mergeMs = 0.0;
    double layoutMs = 0.0;
    double treemapMs = 0.0;
    double historyMs = 0.0;
    // The text kept for the treemap.
    uint64_t sourceBytes = 0;
    uint32_t rows = 0;
    uint32_t edgesDrawnByDefault = 0;
    // The flow model: functions with a flow, the calls in them, thread starts, programs with threads, and hand-offs.
    uint32_t flows = 0;
    uint32_t calls = 0;
    uint32_t threadStarts = 0;
    uint32_t programs = 0;
    uint32_t handOffs = 0;
    double flowMs = 0.0;
};

struct CodeModel {
    BuildModel build;
    CodeGraph graph;
    CodeLayout layout;
    // The files' text as it was indexed, and the treemaps that draw it, without and with the vendored targets. Empty in a model nothing draws.
    SourceTexts sources;
    TreemapLayout treemap;
    TreemapLayout treemapWithVendored;
    // The commits that changed each file lately, and why there are none when git failed.
    FileHistory history;
    std::string historyError;
    FlowModel flow;
    IndexStats stats;
};

// The treemap the pane shows: with or without the vendored targets.
inline auto treemapOf(const CodeModel& model, bool vendored) -> const TreemapLayout& {
    return vendored ? model.treemapWithVendored : model.treemap;
}

// The days the history goes back.
inline constexpr uint32_t churnDays = 90;

struct IndexOptions {
    std::string platform;
    std::string config;
    // A file `--dump-targets` wrote, read instead of running the build.
    std::string targetsFile;
    // Only units whose source contains this text; for a quick look at one library. Empty indexes all.
    std::string only;
    // The index cache's folder, relative to the working directory; one folder per variant inside it. Empty: no cache.
    std::string cacheFolder = ".ngen-code";
    // Parse every unit even when the cache has it, and store the results again.
    bool fresh = false;
    // The tree to index; empty: the working directory. Its build model comes from its own `--dump-targets`, or when that fails and
    // `fallbackBuild` is set, from that model rebased onto the tree with `fallbackExtraSources` (rebaseBuildModel).
    std::string root;
    const BuildModel* fallbackBuild = nullptr;
    std::vector<std::string> fallbackExtraSources;
    // Folders of the tree that are links to the working directory's (a base's external/): its build's globs do not follow links, so a
    // target's sources in them come from `fallbackBuild`.
    std::vector<std::string> linkedFolders;
    // A cache folder read when the own has no entry that holds (IndexCache's seed); empty: none.
    std::string cacheSeed;
    // Lay the graph out; a model nothing draws (a base commit's) leaves it out.
    bool layout = true;
};

// Runs the whole flow on the calling thread, the units on the job system's workers. The job system must be running.
auto buildCodeModel(const IndexOptions& options, std::atomic<uint32_t>* unitsDone = nullptr, std::atomic<uint32_t>* unitsTotal = nullptr)
    -> std::expected<std::shared_ptr<const CodeModel>, std::string>;

struct ChangeSet;

// Where the changes against a base are: the base's worktree being made or moved, the base being indexed, the two models compared.
enum class DiffStage : uint8_t {
    Idle,
    Preparing,
    Indexing,
    Comparing,
};

auto diffStageName(DiffStage stage) -> std::string_view;

// The base's model kept between comparisons, so a new head compares without indexing the base again.
struct BaseCache {
    std::string revision;
    std::shared_ptr<const CodeModel> model;
    BaseTree tree;
};

// Changes against a base (src/code/README.md, "Changes"): the base's worktree under `<options.cacheFolder or .ngen-code>/base`, its model
// (from `cache` when it is the same commit), git's lines, and the comparison with `head`. On the calling thread; the job system must run.
auto buildChangeSet(const IndexOptions& options, std::shared_ptr<const CodeModel> head, const std::string& asked, BaseCache& cache, std::atomic<uint8_t>* stage = nullptr, std::atomic<uint32_t>* unitsDone = nullptr, std::atomic<uint32_t>* unitsTotal = nullptr)
    -> std::expected<std::shared_ptr<const ChangeSet>, std::string>;

// The model the program shows, and the index that makes the next one: started on its own thread, taken by the main thread when ready.
class CodeProject {
public:
    explicit CodeProject(IndexOptions options);
    CodeProject(const CodeProject&) = delete;
    auto operator=(const CodeProject&) -> CodeProject& = delete;
    ~CodeProject();

    // Starts an index unless one is running; `fresh` parses every unit, past the cache. Main thread.
    auto reindex(bool fresh = false) -> void;
    // Takes a finished index; true when the model changed. Main thread, once a frame.
    auto poll() -> bool;
    auto indexing() const -> bool { return running.load(); }
    auto unitsDone() const -> uint32_t { return done.load(); }
    auto unitsTotal() const -> uint32_t { return total.load(); }
    auto model() const -> const std::shared_ptr<const CodeModel>& { return current; }
    auto lastError() const -> const std::string& { return error; }
    auto options() const -> const IndexOptions& { return indexOptions; }

    // Compare with a base (a revision, or head, last, branch): made on a thread of its own once the model is ready, and made again when
    // the model changes, against the same base model while the base is the same commit. Main thread.
    auto setBase(const std::string& asked) -> void;
    // Drop the base and its changes. Main thread.
    auto clearBase() -> void;
    auto baseAsked() const -> const std::string& { return wantedBase; }
    // The changes of the current model, or null: none asked for, not made yet, or made for a model before this one.
    auto changes() const -> std::shared_ptr<const ChangeSet>;
    auto diffing() const -> bool { return diffRunning.load(); }
    auto diffStage() const -> DiffStage { return (DiffStage) stage.load(); }
    auto baseUnitsDone() const -> uint32_t { return baseDone.load(); }
    auto baseUnitsTotal() const -> uint32_t { return baseTotal.load(); }
    auto diffError() const -> const std::string& { return changesError; }
    // A base is asked for and its changes are neither made nor failed: being made, or waiting for the model.
    auto diffPending() const -> bool { return !wantedBase.empty() && changes() == nullptr && changesError.empty(); }

private:
    IndexOptions indexOptions;
    std::shared_ptr<const CodeModel> current;
    std::string error;
    std::jthread worker;
    std::atomic<bool> running = false;
    std::atomic<uint32_t> done = 0;
    std::atomic<uint32_t> total = 0;
    std::mutex resultMutex;
    bool resultReady = false;
    std::expected<std::shared_ptr<const CodeModel>, std::string> result;

    auto startDiff() -> void;
    std::string wantedBase;
    std::shared_ptr<const ChangeSet> currentChanges;
    std::string changesError;
    // The base and the model the last failure was for, so a failure is not tried again until one of them changes.
    std::string failedBase;
    std::shared_ptr<const CodeModel> failedHead;
    BaseCache baseCache;
    std::jthread diffWorker;
    std::atomic<bool> diffRunning = false;
    std::atomic<uint8_t> stage = 0;
    std::atomic<uint32_t> baseDone = 0;
    std::atomic<uint32_t> baseTotal = 0;
    std::mutex diffMutex;
    bool diffReady = false;
    std::string diffAsked;
    std::shared_ptr<const CodeModel> diffHead;
    std::expected<std::shared_ptr<const ChangeSet>, std::string> diffResult;
};
