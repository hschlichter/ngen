#pragma once

#include "rpcserver.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

class ConsoleCommands;
class RpcRegistry;

// The Console pane's log: the editor's own events, read from its ring, and those of the 3D View's hosted view and the asset server in its
// working directory, which it subscribes to (log.subscribe) as ngen-introspect's Log pane does. One list in the order the events arrive (the pane shows them in time order),
// each line naming the process it came from. Its command line runs the editor's console commands, as a --script line does; the command and
// its answer are events in the editor's log (ConsoleCommand, ConsoleAnswered), so they are in the list and in every other reader of the log.
// Both carry the command's number (the field `command`), and the answer's line names the command's line (answerTo), so the pane draws them
// as a pair.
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
        nlohmann::json fields; // the event's fields, an object
        uint64_t answerTo = 0; // a ConsoleAnswered line: the seq of its ConsoleCommand line, while that is kept
    };
    // What the Console pane shows: the processes, severities and connection events it shows, its text filter, whether it follows the newest
    // line, whether the details are open and their height; and, which it sets every frame it draws, the rows it shows and those selected, the selected events and the last copy. The pane
    // reads it at the start of a frame and sets it at the end, so console.view changes it between frames.
    struct Shown {
        bool editor = true;
        bool view = true;
        bool asset = true;
        bool info = true;
        bool warnings = true;
        bool errors = true;
        bool connections = false;
        std::string text;
        bool follow = true;
        bool details = true;        // the details under the list are open
        float detailsHeight = 0.0f; // their height, as their splitter was dragged; 0 is the first height
        uint64_t lines = 0;
        uint64_t selected = 0;
        nlohmann::json selectedEvents = nlohmann::json::array(); // the first 10, as Copy as JSON copies them
        std::string copied;                                      // the last text copied, its first 4000 characters
    };
    // What console.view asks of the pane besides the filters, done at its next frame: the rows to select (from 1, or counted back from the
    // last when negative; 0 clears), and a copy of them ("lines" or "json").
    struct Request {
        std::optional<std::pair<int64_t, int64_t>> select;
        std::string copy;
        bool scrollDown = false; // follow was turned on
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
    auto setShown(const Shown& shown) -> void;
    auto shownNow() const -> Shown;
    // console.view's parameters: each filter given is set, a selection or a copy waits for the pane.
    auto requestView(const nlohmann::json& params) -> void;
    auto takeRequest() -> Request;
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
    std::map<uint64_t, uint64_t> commandLines; // a command's number to its line's seq
    Shown shown;
    Request request;
    std::chrono::steady_clock::time_point lastTry;
};
