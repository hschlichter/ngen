#include "logstream.h"

#include "log.h"
#include "logring.h"
#include "profile.h"

#include <nlohmann/json.hpp>

#include <format>
#include <tuple>
#include <vector>

namespace logging {

namespace {

auto fieldJson(const FieldValue& value) -> rpc::Json {
    if (const auto* b = std::get_if<bool>(&value)) {
        return *b;
    }
    if (const auto* i = std::get_if<int64_t>(&value)) {
        return *i;
    }
    if (const auto* d = std::get_if<double>(&value)) {
        return *d;
    }
    return std::get<std::string>(value);
}

// An event as it travels: the JSONL line's fields, plus seq.
auto eventJson(const Event& event) -> rpc::Json {
    auto fields = rpc::Json::object();
    for (const auto& field : event.fields) {
        fields[field.key] = fieldJson(field.value);
    }
    return {
        {"seq", event.seq},
        {"ts_ns", event.tsNs},
        {"thread", event.thread},
        {"severity", severityName(event.severity)},
        {"category", event.category},
        {"type", event.type},
        {"name", event.name},
        {"text", event.text},
        {"fields", std::move(fields)},
    };
}

} // namespace

LogStream::LogStream(RpcServer& rpcServer, std::string processName) : server(rpcServer), process(std::move(processName)) {
    thread = std::thread([this] { loop(); });
}

LogStream::~LogStream() {
    running.store(false);
    if (thread.joinable()) {
        thread.join();
    }
}

auto LogStream::handle(RpcServer::ConnectionId connection, const rpc::Json& message) -> bool {
    if (rpc::messageKind(message) != rpc::MessageKind::Request) {
        return false;
    }
    const auto& method = message["method"];
    if (method != "log.subscribe" && method != "log.unsubscribe" && method != "log.mark") {
        return false;
    }
    const auto& id = message["id"];
    if (method == "log.mark") {
        // An event a caller writes into this process's log, to find a point in it: once a subscriber has received the seq answered, it has
        // every event logged before the mark.
        auto params = message.contains("params") && message["params"].is_object() ? message["params"] : rpc::Json::object();
        auto text = params.contains("text") && params["text"].is_string() ? params["text"].get<std::string>() : std::string();
        LOG_EVENT("Engine", "LogMark", process).text(text.empty() ? std::string("log mark") : text);
        // The mark's seq, or a later event's when another thread logged meanwhile: either is received after the mark.
        std::ignore = server.send(connection, rpc::makeResult(id, {{"seq", ring().head() - 1}}));
        return true;
    }
    if (method == "log.unsubscribe") {
        {
            std::lock_guard lock(mutex);
            subscribers.erase(connection);
        }
        // A small answer: unsent only when the connection is gone or no longer read, and its close says so.
        std::ignore = server.send(connection, rpc::makeResult(id, rpc::Json::object()));
        return true;
    }
    auto params = message.contains("params") && message["params"].is_object() ? message["params"] : rpc::Json::object();
    auto sinceNs = params.value("since_ns", (uint64_t) 0);
    auto cursor = sinceNs > 0 ? ring().firstAtOrAfter(sinceNs) : ring().oldest();
    // Answered before the subscription starts, so the reply comes ahead of the first batch. Not sent, there is nothing to stream to.
    auto sent = server.send(connection, rpc::makeResult(id, {{"process", process}, {"from", cursor}, {"head", ring().head()}}));
    if (!sent) {
        return true;
    }
    {
        std::lock_guard lock(mutex);
        subscribers[connection] = Subscriber{.cursor = cursor};
    }
    return true;
}

auto LogStream::disconnected(RpcServer::ConnectionId connection) -> void {
    std::lock_guard lock(mutex);
    subscribers.erase(connection);
}

auto LogStream::pump() -> bool {
    bool caughtUp = true;
    // Subscribers a batch couldn't be sent to: they get no more, and the failure is logged once the lock is released.
    std::vector<std::pair<RpcServer::ConnectionId, RpcSendError>> failed;
    {
        std::lock_guard lock(mutex);
        caughtUp = pumpLocked(failed);
        for (const auto& [connection, error] : failed) {
            subscribers.erase(connection);
        }
    }
    for (const auto& [connection, error] : failed) {
        if (error.failure != RpcSendFailure::Gone) {
            LOG_WARNING("Engine", "LogStreamStopped", "log")
                .text(std::format("log: connection {} gets no more events: {}", connection, rpcSendErrorText(error)))
                .field("connection", (int64_t) connection)
                .field("failure", rpcSendFailureName(error.failure));
        }
    }
    return caughtUp;
}

auto LogStream::pumpLocked(std::vector<std::pair<RpcServer::ConnectionId, RpcSendError>>& failed) -> bool {
    bool caughtUp = true;
    std::vector<Event> events;
    for (auto& [connection, subscriber] : subscribers) {
        while (subscriber.cursor < ring().head()) {
            if (server.queuedBytes(connection) > maxQueuedBytes) {
                caughtUp = false;
                break;
            }
            events.clear();
            auto read = ring().read(subscriber.cursor, maxEventsPerNotification, events);
            subscriber.cursor = read.next;
            auto list = rpc::Json::array();
            for (const auto& event : events) {
                list.push_back(eventJson(event));
            }
            auto sent = server.send(connection, rpc::makeNotification("log.events", {{"process", process}, {"dropped", read.dropped}, {"events", std::move(list)}}));
            if (!sent) {
                failed.emplace_back(connection, sent.error());
                break;
            }
        }
    }
    return caughtUp;
}

auto LogStream::loop() -> void {
    profile::registerThread("Log I/O");
    uint64_t sent = ring().head();
    while (running.load()) {
        {
            PROFILE_ZONE_DETAIL("LogWait", Wait);
            ring().waitFor(sent + batchEvents, batchInterval);
        }
        sent = ring().head();
        PROFILE_ZONE_DETAIL("LogSend", Io);
        pump();
    }
}

auto LogStream::finish(std::chrono::milliseconds timeout) -> void {
    auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        bool caughtUp = pump();
        bool written = true;
        {
            std::lock_guard lock(mutex);
            for (const auto& [connection, subscriber] : subscribers) {
                if (server.queuedBytes(connection) > 0) {
                    written = false;
                }
            }
        }
        if (caughtUp && written) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

} // namespace logging
