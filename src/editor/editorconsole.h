#pragma once

#include "rpcserver.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

class ConsoleCommands;
class RpcRegistry;

// The Console pane's log: the editor's own events, read from its ring, and those of the 3D View's hosted view and the asset server in its
// working directory, which it subscribes to (log.subscribe) as ngen-introspect's Log pane does. One list in the order the events arrive,
// each line naming the process it came from. Its command line runs the editor's console commands, as a --script line does; the command and
// its answer are events in the editor's log (ConsoleCommand, ConsoleAnswered), so they are in the list and in every other reader of the log.
//
// The subscriptions run on the endpoint's I/O thread; the lines are kept under a lock and the pane reads them on the main thread. A process
// that restarts is subscribed to again, from the last event received of it.
class EditorConsole {
public:
    struct Line {
        uint64_t seq = 0; // counting every line kept, from 1
        uint64_t tsNs = 0;
        std::string source; // "editor", "view", "asset"
        int pid = 0;
        std::string severity; // "info", "warning", "error"
        std::string category;
        std::string type;
        std::string name;
        std::string text;
    };
    struct Source {
        std::string kind;
        int pid = 0;
        uint16_t port = 0;
        bool subscribed = false;
        uint64_t lines = 0;    // received since the editor started
        uint64_t lastTsNs = 0; // the last event received, to subscribe again after it
        std::string error;     // why it isn't subscribed
    };

    EditorConsole();
    EditorConsole(const EditorConsole&) = delete;
    auto operator=(const EditorConsole&) -> EditorConsole& = delete;
    ~EditorConsole();

    // Once a frame, on the main thread: takes the editor's new events from its ring, and subscribes to the hosted view (`viewPid`, 0 while
    // none is attached) and the asset server when it isn't (once a second).
    auto update(int viewPid) -> void;
    // The lines kept with seq above `after`, appended to `out`; the seq of the newest line kept.
    auto linesAfter(uint64_t after, std::vector<Line>& out) const -> uint64_t;
    // The oldest seq kept: lines before it were let go.
    auto oldestSeq() const -> uint64_t;
    // Runs one line of the editor's console: its command and its arguments, as a --script line, the answer logged.
    auto run(const ConsoleCommands& console, const RpcRegistry& registry, const std::string& line) -> void;
    auto commandsRun() const -> uint64_t {
        return commands;
    }
    auto sources() const -> std::vector<Source>;
    // The JSON of the console record.
    auto record() const -> nlohmann::json;

    static constexpr size_t kept = 20000;

private:
    auto subscribe(Source& source, const std::string& kind, int pid) -> void;
    auto keep(Line line) -> void; // under the lock

    RpcServer rpc;
    mutable std::mutex mutex;
    std::deque<Line> lines;
    uint64_t nextSeq = 1;
    Source view;
    Source asset;
    std::optional<RpcServer::ConnectionId> viewConnection;
    std::optional<RpcServer::ConnectionId> assetConnection;
    uint64_t ringCursor = 0;
    uint64_t ringDropped = 0;
    uint64_t commands = 0;
    std::chrono::steady_clock::time_point lastTry;
};
