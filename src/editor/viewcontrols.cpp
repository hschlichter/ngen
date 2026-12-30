#include "viewcontrols.h"

#include "log.h"

#include <algorithm>
#include <array>
#include <format>
#include <utility>

namespace {

constexpr auto statusInterval = std::chrono::milliseconds(250);
constexpr auto windowsInterval = std::chrono::seconds(1);
constexpr auto cameraInterval = std::chrono::milliseconds(250);
constexpr auto camerasInterval = std::chrono::seconds(2);
constexpr auto cvarsInterval = std::chrono::milliseconds(500);

constexpr std::array<const char*, 4> tools = {"select", "translate", "rotate", "scale"};

} // namespace

auto ViewControls::ask(const std::string& kind, const std::string& method, const nlohmann::json& params, std::function<void(const nlohmann::json&)> take) -> bool {
    int pid = 0;
    {
        std::lock_guard lock(mutex);
        if (std::ranges::find(pending, kind) != pending.end()) {
            return false;
        }
        pid = state.pid;
        if (pid == 0 || views == nullptr) {
            return false;
        }
        pending.push_back(kind);
        state.callsSent++;
    }
    bool sent = views->request(pid, method, params, [this, kind, method, take = std::move(take)](const nlohmann::json& result, const std::string& error) {
        std::lock_guard lock(mutex);
        std::erase(pending, kind);
        if (!error.empty()) {
            state.callsFailed++;
            state.lastError = std::format("{}: {}", method, error);
            return;
        }
        // Every method asked here answers an object; anything else is reported, not read.
        if (!result.is_object()) {
            state.callsFailed++;
            state.lastError = std::format("{}: the view answered {}, not an object", method, result.type_name());
            return;
        }
        take(result);
    });
    if (!sent) {
        std::lock_guard lock(mutex);
        std::erase(pending, kind);
    }
    return sent;
}

auto ViewControls::request(const std::string& method, const nlohmann::json& params, Done done) -> bool {
    int pid = 0;
    {
        std::lock_guard lock(mutex);
        pid = state.pid;
        if (pid == 0 || views == nullptr) {
            return false;
        }
        state.callsSent++;
    }
    return views->request(pid, method, params, [this, method, done = std::move(done)](const nlohmann::json& result, const std::string& error) {
        std::function<void()> wake;
        {
            std::lock_guard lock(mutex);
            if (!error.empty()) {
                state.callsFailed++;
                state.lastError = std::format("{}: {}", method, error);
            }
            answered.push_back([done, result, error] {
                done(result, error);
            });
            wake = wakeMain;
        }
        if (wake) {
            wake();
        }
    });
}

auto ViewControls::setWake(std::function<void()> wake) -> void {
    std::lock_guard lock(mutex);
    wakeMain = std::move(wake);
}

auto ViewControls::refreshCameras() -> void {
    lastCameras = {};
}

auto ViewControls::update(EditorViews& editorViews, int pid, bool cameraShown) -> void {
    views = &editorViews;
    std::vector<std::function<void()>> toRun;
    {
        std::lock_guard lock(mutex);
        toRun = std::exchange(answered, {});
    }
    for (const auto& run : toRun) {
        run();
    }
    std::string toolToSend;
    {
        std::lock_guard lock(mutex);
        if (state.pid != pid) {
            state = State{.pid = pid, .tool = state.tool};
            pending.clear();
            lastStatus = {};
            lastWindows = {};
            lastCamera = {};
            lastCameras = {};
            lastCvars = {};
        }
        if (pid != 0 && toolSentTo != pid) {
            toolSentTo = pid;
            toolToSend = state.tool;
        }
    }
    if (pid == 0) {
        return;
    }
    if (!toolToSend.empty()) {
        bool sent = ask("tool", "view.gizmo.tool", {{"tool", toolToSend}}, [](const nlohmann::json&) {});
        if (!sent) {
            std::lock_guard lock(mutex);
            toolSentTo = 0;
        }
    }
    auto now = std::chrono::steady_clock::now();
    if (now - lastStatus >= statusInterval) {
        lastStatus = now;
        ask("status", "view.status", nlohmann::json::object(), [this](const nlohmann::json& result) {
            state.status = result;
        });
    }
    if (now - lastWindows >= windowsInterval) {
        lastWindows = now;
        ask("windows", "view.ui.windows", nlohmann::json::object(), [this](const nlohmann::json& result) {
            state.windows.clear();
            for (const auto& window : result.value("windows", nlohmann::json::array())) {
                state.windows.push_back({
                    .name = window.value("name", std::string()),
                    .title = window.value("title", std::string()),
                    .menu = window.value("menu", std::string()),
                    .open = window.value("open", false),
                });
            }
        });
    }
    if (now - lastCvars >= cvarsInterval) {
        lastCvars = now;
        uint64_t setsBefore = 0;
        {
            std::lock_guard lock(mutex);
            setsBefore = cvarSets;
        }
        ask("cvars", "cvar.get", nlohmann::json::object(), [this, setsBefore](const nlohmann::json& result) {
            // A read sent before a set would bring back the old values: the next one reads them.
            if (cvarSets != setsBefore) {
                return;
            }
            for (const auto& value : result.value("values", nlohmann::json::array())) {
                auto name = value.value("name", std::string());
                state.cvars[name] = value.value("value", nlohmann::json());
                state.cvarInfo[name] = value;
            }
        });
    }
    if (!cameraShown) {
        return;
    }
    if (now - lastCamera >= cameraInterval) {
        lastCamera = now;
        ask("camera", "view.camera.get", nlohmann::json::object(), [this](const nlohmann::json& result) {
            state.camera = result;
        });
    }
    if (now - lastCameras >= camerasInterval) {
        lastCameras = now;
        ask("cameras", "view.camera.list", nlohmann::json::object(), [this](const nlohmann::json& result) {
            state.sceneCameras.clear();
            for (const auto& camera : result.value("cameras", nlohmann::json::array())) {
                state.sceneCameras.push_back(camera);
            }
        });
    }
}

auto ViewControls::snapshot() const -> State {
    std::lock_guard lock(mutex);
    return state;
}

auto ViewControls::setTool(const std::string& tool) -> std::optional<std::string> {
    if (std::ranges::find(tools, tool) == tools.end()) {
        return std::format("no tool '{}': select, translate, rotate or scale", tool);
    }
    {
        std::lock_guard lock(mutex);
        if (state.tool == tool) {
            return std::nullopt;
        }
        state.tool = tool;
        toolSentTo = 0;
    }
    LOG_EVENT("Editor", "ToolChanged", "editor").text(std::format("tool {}", tool)).field("tool", tool);
    return std::nullopt;
}

auto ViewControls::tool() const -> std::string {
    std::lock_guard lock(mutex);
    return state.tool;
}

auto ViewControls::openWindow(const std::string& name, bool open) -> void {
    {
        std::lock_guard lock(mutex);
        for (auto& window : state.windows) {
            if (window.name == name) {
                window.open = open;
            }
        }
    }
    ask("window " + name, "view.ui.window", {{"name", name}, {"open", open}}, [](const nlohmann::json&) {});
    lastWindows = {};
}

auto ViewControls::call(const std::string& method, const nlohmann::json& params) -> void {
    ask(method, method, params, [](const nlohmann::json&) {});
    lastCamera = {};
}

auto ViewControls::setCvars(const nlohmann::json& values) -> void {
    uint64_t set = 0;
    {
        std::lock_guard lock(mutex);
        for (const auto& [name, value] : values.items()) {
            state.cvars[name] = value;
        }
        set = ++cvarSets;
    }
    ask(std::format("cvar.set {}", set), "cvar.set", {{"values", values}}, [](const nlohmann::json&) {});
}

auto ViewControls::record() const -> nlohmann::json {
    std::lock_guard lock(mutex);
    auto windows = nlohmann::json::array();
    for (const auto& window : state.windows) {
        if (window.open) {
            windows.push_back(window.name);
        }
    }
    auto cameras = nlohmann::json::array();
    for (const auto& camera : state.sceneCameras) {
        cameras.push_back(camera.value("path", std::string()));
    }
    nlohmann::json out = {
        {"pid", state.pid},
        {"tool", state.tool},
        {"lightingMode", state.cvars.value("render.lightingMode", nlohmann::json())}, // null until the view's cvars are read
        {"windowsOpen", windows},
        {"windowsKnown", state.windows.size()},
        {"cameras", cameras},
        {"status", state.status},
        {"callsSent", state.callsSent},
        {"callsFailed", state.callsFailed},
    };
    if (!state.lastError.empty()) {
        out["lastError"] = state.lastError;
    }
    return out;
}
