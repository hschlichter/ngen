#include "editorconsole.h"

#include "consolecommands.h"
#include "log.h"
#include "logring.h"
#include "rpcdiscovery.h"
#include "rpcregistry.h"

#include <algorithm>
#include <format>
#include <variant>

namespace {

constexpr auto connectInterval = std::chrono::seconds(1);
constexpr size_t answerShown = 2000; // characters of an answer put in the log

auto fieldsJson(const std::vector<logging::Field>& fields) -> nlohmann::json {
    auto out = nlohmann::json::object();
    for (const auto& field : fields) {
        std::visit(
            [&](const auto& value) {
                out[field.key] = value;
            },
            field.value);
    }
    return out;
}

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
                .fields = event.contains("fields") && event["fields"].is_object() ? event["fields"] : nlohmann::json::object(),
            });
        }
    });
    rpc.setConnectionHandler([this](RpcServer::ConnectionId connection, const std::optional<RpcClosed>& closed) {
        // Opened, or closed by the editor's own stop as it ends.
        if (!closed || closed->reason == RpcClose::Stopped) {
            return;
        }
        // The other end closed it, or the editor did: its text says why.
        auto why = closed->reason == RpcClose::Peer ? std::string("closed the connection") : std::format("lost its connection: {}", closed->text);
        std::lock_guard lock(mutex);
        if (viewConnection && *viewConnection == connection) {
            viewConnection.reset();
            view.subscribed = false;
            view.error = std::format("ngen-view {} {}", view.pid, why);
        }
        if (assetConnection && *assetConnection == connection) {
            assetConnection.reset();
            asset.subscribed = false;
            asset.error = std::format("the asset server (pid {}) {}", asset.pid, why);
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
    if (line.source == "editor" && line.category == "Editor" && line.fields.contains("command") && line.fields["command"].is_number()) {
        auto command = line.fields["command"].get<uint64_t>();
        if (line.type == "ConsoleCommand") {
            commandLines[command] = line.seq;
        } else if (line.type == "ConsoleAnswered") {
            auto found = commandLines.find(command);
            if (found != commandLines.end()) {
                line.answerTo = found->second;
                commandLines.erase(found);
            }
        }
    }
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
                .fields = fieldsJson(event.fields),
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
    auto number = ++commands;
    LOG_EVENT("Editor", "ConsoleCommand", name).text(std::format("> {}", line.substr(start))).field("command", number);
    if (name == "help") {
        std::string list;
        for (const auto& command : console.names()) {
            list += list.empty() ? command : " " + command;
        }
        LOG_EVENT("Editor", "ConsoleAnswered", name).text(std::format("console commands (Tab completes one): {}", list)).field("command", number);
        return;
    }
    std::string error;
    bool sent = console.run(
        registry, name, args, [name, number](const RpcReply& reply) {
            if (!reply.ok) {
                LOG_ERROR("Editor", "ConsoleAnswered", name).text(std::format("{}: {}", name, reply.message)).field("command", number);
                return;
            }
            auto text = reply.result != nullptr ? reply.result->dump() : std::string("{}");
            if (text.size() > answerShown) {
                text = std::format("{}... ({} characters)", text.substr(0, answerShown), text.size());
            }
            LOG_EVENT("Editor", "ConsoleAnswered", name).text(text).field("command", number);
        },
        error);
    if (!sent) {
        LOG_ERROR("Editor", "ConsoleAnswered", name).text(std::format("{}  (`help` lists the console commands)", error)).field("command", number);
    }
}

auto EditorConsole::sources() const -> std::vector<Source> {
    std::lock_guard lock(mutex);
    return {view, asset};
}

auto EditorConsole::setShown(const Shown& next) -> void {
    std::lock_guard lock(mutex);
    shown = next;
}

auto EditorConsole::shownNow() const -> Shown {
    std::lock_guard lock(mutex);
    return shown;
}

auto EditorConsole::requestView(const nlohmann::json& params) -> void {
    std::lock_guard lock(mutex);
    auto flag = [&](const char* key, bool& value) {
        if (params.contains(key)) {
            value = params[key].get<bool>();
        }
    };
    flag("editor", shown.editor);
    flag("view", shown.view);
    flag("asset", shown.asset);
    flag("info", shown.info);
    flag("warnings", shown.warnings);
    flag("errors", shown.errors);
    flag("connections", shown.connections);
    flag("follow", shown.follow);
    flag("details", shown.details);
    if (params.contains("follow") && shown.follow) {
        request.scrollDown = true;
    }
    if (params.contains("detailsHeight")) {
        shown.detailsHeight = std::max(0.0f, params["detailsHeight"].get<float>());
    }
    if (params.contains("text")) {
        shown.text = params["text"].get<std::string>();
    }
    if (params.contains("select")) {
        const auto& rows = params["select"];
        if (rows.empty()) {
            request.select = std::pair<int64_t, int64_t>(0, 0);
        } else {
            request.select = std::pair<int64_t, int64_t>(rows.front().get<int64_t>(), rows.back().get<int64_t>());
        }
    }
    if (params.contains("copy")) {
        request.copy = params["copy"].get<std::string>();
    }
}

auto EditorConsole::takeRequest() -> Request {
    std::lock_guard lock(mutex);
    auto taken = std::move(request);
    request = Request{};
    return taken;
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
        {"pane",
         {
             {"processes", {{"editor", shown.editor}, {"view", shown.view}, {"asset", shown.asset}}},
             {"severities", {{"info", shown.info}, {"warnings", shown.warnings}, {"errors", shown.errors}}},
             {"connections", shown.connections},
             {"text", shown.text},
             {"follow", shown.follow},
             {"details", shown.details},
             {"detailsHeight", shown.detailsHeight},
             {"shown", shown.lines},
             {"selected", shown.selected},
             {"selectedEvents", shown.selectedEvents},
             {"copied", shown.copied},
         }},
    };
}
