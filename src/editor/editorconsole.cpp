#include "editorconsole.h"

#include "consolecommands.h"
#include "log.h"
#include "logring.h"
#include "rpcdiscovery.h"
#include "rpcregistry.h"

#include <algorithm>
#include <format>

namespace {

constexpr auto connectInterval = std::chrono::seconds(1);
constexpr size_t answerShown = 2000; // characters of an answer put in the log

} // namespace

EditorConsole::EditorConsole() {
    rpc.setRequestHandler([this](RpcServer::ConnectionId from, const rpc::Json& message, std::vector<std::byte>) {
        if (message.value("method", std::string()) != "log.events") {
            return;
        }
        const auto& params = message.contains("params") ? message["params"] : rpc::Json::object();
        if (!params.contains("events") || !params["events"].is_array()) {
            return;
        }
        std::lock_guard lock(mutex);
        Source* source = nullptr;
        if (viewConnection && *viewConnection == from) {
            source = &view;
        } else if (assetConnection && *assetConnection == from) {
            source = &asset;
        }
        if (source == nullptr) {
            return;
        }
        for (const auto& event : params["events"]) {
            auto tsNs = event.value("ts_ns", (uint64_t) 0);
            source->lines++;
            source->lastTsNs = std::max(source->lastTsNs, tsNs);
            keep({
                .tsNs = tsNs,
                .source = source->kind,
                .pid = source->pid,
                .severity = event.value("severity", std::string()),
                .category = event.value("category", std::string()),
                .type = event.value("type", std::string()),
                .name = event.value("name", std::string()),
                .text = event.value("text", std::string()),
            });
        }
    });
    rpc.setConnectionHandler([this](RpcServer::ConnectionId closed, bool connected) {
        if (connected) {
            return;
        }
        std::lock_guard lock(mutex);
        if (viewConnection && *viewConnection == closed) {
            viewConnection.reset();
            view.subscribed = false;
            view.error = std::format("ngen-view {} closed the connection", view.pid);
        }
        if (assetConnection && *assetConnection == closed) {
            assetConnection.reset();
            asset.subscribed = false;
            asset.error = std::format("the asset server (pid {}) closed the connection", asset.pid);
        }
    });
    view.kind = "view";
    asset.kind = "asset";
    // From the events the editor logged before the console was made: its start.
    ringCursor = logging::ring().oldest();
    rpc.startWithoutListening();
}

EditorConsole::~EditorConsole() {
    rpc.stop();
}

auto EditorConsole::keep(Line line) -> void {
    line.seq = nextSeq++;
    lines.push_back(std::move(line));
    while (lines.size() > kept) {
        lines.pop_front();
    }
}

auto EditorConsole::update(int viewPid) -> void {
    std::vector<logging::Event> events;
    auto read = logging::ring().read(ringCursor, 4096, events);
    ringCursor = read.next;
    {
        std::lock_guard lock(mutex);
        ringDropped += read.dropped;
        for (auto& event : events) {
            keep({
                .tsNs = event.tsNs,
                .source = "editor",
                .pid = 0,
                .severity = logging::severityName(event.severity),
                .category = std::move(event.category),
                .type = std::move(event.type),
                .name = std::move(event.name),
                .text = std::move(event.text),
            });
        }
    }
    auto now = std::chrono::steady_clock::now();
    if (now - lastTry < connectInterval) {
        return;
    }
    lastTry = now;
    bool viewWanted = false;
    bool assetWanted = false;
    {
        std::lock_guard lock(mutex);
        viewWanted = viewPid != 0 && (!viewConnection || view.pid != viewPid);
        assetWanted = !assetConnection;
        if (viewPid == 0) {
            view.error = "no view is attached";
        }
    }
    if (!viewWanted && !assetWanted) {
        return;
    }
    auto endpoints = listRpcEndpoints();
    auto find = [&](const std::string& kind, int pid) -> std::optional<RpcEndpointInfo> {
        for (const auto& endpoint : endpoints) {
            if (endpoint.kind == kind && (pid == 0 || endpoint.pid == pid)) {
                return endpoint;
            }
        }
        return std::nullopt;
    };
    if (viewWanted) {
        if (auto endpoint = find("view", viewPid)) {
            std::lock_guard lock(mutex);
            view.port = endpoint->port;
            subscribe(view, "view", viewPid);
        } else {
            std::lock_guard lock(mutex);
            view.error = std::format("ngen-view {} isn't in .ngen-discovery", viewPid);
        }
    }
    if (assetWanted) {
        if (auto endpoint = find("asset", 0)) {
            std::lock_guard lock(mutex);
            asset.port = endpoint->port;
            subscribe(asset, "asset", endpoint->pid);
        } else {
            std::lock_guard lock(mutex);
            asset.error = "no asset server runs in this directory";
        }
    }
}

// Under the lock. A process subscribed to before gets its events after the last one received; a new one from its start.
auto EditorConsole::subscribe(Source& source, const std::string& kind, int pid) -> void {
    auto opened = rpc.connect(source.port);
    if (!opened) {
        source.error = std::format("cannot reach {} {} on port {}: {}", kind, pid, source.port, opened.error());
        return;
    }
    auto params = rpc::Json::object();
    if (source.pid == pid && source.lastTsNs != 0) {
        params["since_ns"] = source.lastTsNs + 1;
    }
    source.pid = pid;
    source.subscribed = true;
    source.error.clear();
    if (kind == "view") {
        viewConnection = *opened;
    } else {
        assetConnection = *opened;
    }
    rpc.call(*opened, "log.subscribe", params, [](const rpc::Json&, std::vector<std::byte>) {});
}

auto EditorConsole::linesAfter(uint64_t after, std::vector<Line>& out) const -> uint64_t {
    std::lock_guard lock(mutex);
    if (lines.empty()) {
        return after;
    }
    auto first = lines.front().seq;
    size_t start = after < first ? 0 : (size_t) (after + 1 - first);
    for (auto i = start; i < lines.size(); i++) {
        out.push_back(lines[i]);
    }
    return lines.back().seq;
}

auto EditorConsole::oldestSeq() const -> uint64_t {
    std::lock_guard lock(mutex);
    return lines.empty() ? nextSeq : lines.front().seq;
}

auto EditorConsole::run(const ConsoleCommands& console, const RpcRegistry& registry, const std::string& line) -> void {
    auto start = line.find_first_not_of(' ');
    if (start == std::string::npos) {
        return;
    }
    auto end = line.find(' ', start);
    auto name = line.substr(start, end == std::string::npos ? std::string::npos : end - start);
    std::string args;
    if (end != std::string::npos) {
        auto argsStart = line.find_first_not_of(' ', end);
        if (argsStart != std::string::npos) {
            args = line.substr(argsStart);
        }
    }
    commands++;
    LOG_EVENT("Editor", "ConsoleCommand", name).text(std::format("> {}", line.substr(start)));
    if (name == "help") {
        std::string list;
        for (const auto& command : console.names()) {
            list += list.empty() ? command : " " + command;
        }
        LOG_EVENT("Editor", "ConsoleAnswered", name).text(std::format("console commands: {}", list));
        return;
    }
    std::string error;
    bool sent = console.run(
        registry, name, args, [name](const RpcReply& reply) {
            if (!reply.ok) {
                LOG_ERROR("Editor", "ConsoleAnswered", name).text(std::format("{}: {}", name, reply.message));
                return;
            }
            auto text = reply.result != nullptr ? reply.result->dump() : std::string("{}");
            if (text.size() > answerShown) {
                text = std::format("{}... ({} characters)", text.substr(0, answerShown), text.size());
            }
            LOG_EVENT("Editor", "ConsoleAnswered", name).text(text);
        },
        error);
    if (!sent) {
        LOG_ERROR("Editor", "ConsoleAnswered", name).text(std::format("{}  (`help` lists the console commands)", error));
    }
}

auto EditorConsole::sources() const -> std::vector<Source> {
    std::lock_guard lock(mutex);
    return {view, asset};
}

auto EditorConsole::record() const -> nlohmann::json {
    std::lock_guard lock(mutex);
    auto source = [](const Source& from) -> nlohmann::json {
        return {
            {"kind", from.kind},
            {"pid", from.pid},
            {"port", from.port},
            {"subscribed", from.subscribed},
            {"lines", from.lines},
            {"error", from.error},
        };
    };
    return {
        {"lines", lines.size()},
        {"kept", kept},
        {"newestSeq", lines.empty() ? 0 : lines.back().seq},
        {"editorDropped", ringDropped},
        {"commandsRun", commands},
        {"sources", {source(view), source(asset)}},
    };
}
