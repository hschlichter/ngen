#pragma once

#include "buildimport.h"
#include "clangindex.h"
#include "codeflow.h"
#include "codegraph.h"
#include "codelayout.h"

#include <atomic>
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <string>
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
    FlowModel flow;
    IndexStats stats;
};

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
};

// Runs the whole flow on the calling thread, the units on the job system's workers. The job system must be running.
auto buildCodeModel(const IndexOptions& options, std::atomic<uint32_t>* unitsDone = nullptr, std::atomic<uint32_t>* unitsTotal = nullptr)
    -> std::expected<std::shared_ptr<const CodeModel>, std::string>;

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
};
