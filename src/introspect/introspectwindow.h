#pragma once

#include "appshell.h"
#include "introspectsession.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// ngen-introspect's window, drawn with Dear ImGui in the app shell, in three panes: the processes with their records on the left, the
// selected record and the log as tabs beside it; every process's events merged by time in the log. Any record is shown the same way:
// objects as a tree, arrays of objects as sortable tables.
class IntrospectWindow {
public:
    explicit IntrospectWindow(IntrospectSession& session);

    // Declares the panes in the shell's pane set and adds the introspect.window record. Once, before the first frame.
    auto start(appshell::Shell& shell) -> void;
    // Draws the whole window into the main viewport. Call between ImGui::NewFrame and ImGui::Render.
    auto draw(appshell::Shell& shell) -> void;
    // Selects a record as soon as a process matching `target` (a kind, or "<kind>:<pid>") is there.
    auto selectWhenAvailable(std::string target, std::string record) -> void;
    // Brings the Log pane to the front of the record's tabs.
    auto showLog() -> void;
    // Events kept in the Log tab; the oldest go first.
    static constexpr size_t maxLogRows = 200'000;
    // A table's sorted row order, and the value it was sorted for.
    struct TableOrder {
        std::vector<int> order;
        uint64_t generation = 0;
    };

private:
    struct LogRow {
        uint64_t tsNs = 0;
        std::string process;
        std::shared_ptr<const rpc::Json> event;
        int severity = 0;       // 0 info, 1 warning, 2 error
        std::string fieldsText; // the fields as compact JSON, for the table and the text filter
    };

    auto drawProcesses(const std::vector<IntrospectSession::Process>& processes) -> void;
    auto drawRecord() -> void;
    auto takeLog() -> void;
    auto logRowVisible(const LogRow& row) const -> bool;
    auto drawLog(const std::vector<IntrospectSession::Process>& processes) -> void;

    IntrospectSession& session;
    bool processesOpen = true;
    bool recordOpen = true;
    bool logOpen = true;
    std::string selectedProcess;
    std::string selectedRecord;
    std::string pendingTarget;
    std::string pendingRecord;
    bool autoRefresh = false;
    int refreshIntervalMs = 500;
    std::chrono::steady_clock::time_point lastFetch;
    // Sorted row order per table, by ImGui id; rebuilt when the sort changes or the value shown is another one (`generation`).
    std::unordered_map<uint32_t, TableOrder> tableOrders;
    // Counts the events selected, so a table in the one shown now is sorted again.
    uint64_t selectedEventGeneration = 0;

    bool openLogTab = false;
    std::vector<IntrospectSession::LogEvent> incoming;
    std::vector<LogRow> logRows; // sorted by time
    std::vector<int> logVisible; // indices into logRows that pass the filters
    bool logVisibleStale = true;
    uint64_t logOriginNs = 0; // the first event received's time; the table's times count from it, an older event's negative
    bool logPaused = false;
    bool logFollow = true;
    float logFollowScrollY = -1.0f; // where following last put the scroll; -1 after the rows changed under it
    // Filters: an event shows when each non-empty filter is a substring of its field.
    std::array<char, 64> logFilterProcess = {};
    std::array<char, 64> logFilterCategory = {};
    std::array<char, 64> logFilterType = {};
    std::array<char, 128> logFilterText = {}; // name, text or fields
    int logMinSeverity = 0;                   // 0 everything, 1 warnings and errors, 2 errors
    std::shared_ptr<const rpc::Json> selectedEvent;
    std::string selectedEventProcess;
};
