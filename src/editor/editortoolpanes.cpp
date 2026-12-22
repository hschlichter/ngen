// EditorPanes' tool panes: LOD and Streaming (the scene's heuristics, edited as attributes where they are authored), Camera (the hosted view's
// camera, driven over its methods), Assets (the asset server the editor links to) and Console (the log of the editor, its view and the asset
// server, and the editor's console commands); and the 3D View pane's buttons (the view's windows, overlays and view mode).

#include "editorpanes.h"

#include "appshell.h"
#include "editorconsole.h"
#include "editorsession.h"
#include "icons.h"
#include "logevent.h"
#include "uistyle.h"
#include "viewcontrols.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <format>

namespace {

const ImVec4 errorText = ImVec4(1.0f, 0.45f, 0.4f, 1.0f);

auto valueText(const nlohmann::json& value) -> std::string {
    if (value.is_string()) {
        return value.get<std::string>();
    }
    return value.dump();
}

// A heuristic value's label in its pane: a streaming heuristic's thresholds are its load radii.
auto valueLabel(const std::string& name, bool streaming) -> const char* {
    if (name == "thresholds") {
        return streaming ? "load radii" : "thresholds";
    }
    if (name == "streaming:unloadThresholds") {
        return "unload radii";
    }
    if (name == "blendThresholds") {
        return "blend";
    }
    if (name == "projectionMethod") {
        return "projection";
    }
    return name.c_str();
}

auto copyText(const std::string& from, char* to, size_t size) -> void {
    auto length = std::min(from.size(), size - 1);
    from.copy(to, length);
    to[length] = '\0';
}

auto clockText(uint64_t tsNs) -> std::string {
    auto seconds = (std::time_t) (tsNs / 1000000000ull);
    std::tm local{};
    localtime_r(&seconds, &local);
    return std::format("{:02}:{:02}:{:02}.{:03}", local.tm_hour, local.tm_min, local.tm_sec, (int) ((tsNs / 1000000ull) % 1000));
}

// A log event's time, which is CLOCK_MONOTONIC (shared by every process on the machine), on the wall clock.
auto eventClockText(uint64_t tsNs) -> std::string {
    auto wallNs = (uint64_t) std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto monotonicNs = logging::now();
    auto ago = monotonicNs > tsNs ? monotonicNs - tsNs : 0;
    return clockText(wallNs - ago);
}

auto numberText(const nlohmann::json& value, const char* key) -> std::string {
    if (!value.contains(key) || !value[key].is_number()) {
        return std::string();
    }
    return std::format("{:.0f}", value[key].get<double>());
}

} // namespace

auto EditorPanes::drawHeuristics(EditorSession& session, bool streaming) -> void {
    if (!session.stage().isOpen()) {
        ImGui::TextDisabled("No scene open.");
        return;
    }
    const auto& heuristicsCache = session.stage().heuristics();
    auto heuristicsMs = session.stage().heuristicsMs();
    size_t shownRows = 0;
    for (const auto& heuristic : heuristicsCache) {
        if ((heuristic.domain == "streaming") == streaming) {
            shownRows++;
        }
    }
    ImGui::TextDisabled("%zu %s heuristics in what is loaded, read on the stage's thread in %.1f ms. Heuristics inside payloads not loaded show once the Scene pane loads them.", shownRows, streaming ? "streaming" : "LOD", heuristicsMs);
    ImGui::TextDisabled("Enter authors a value where the heuristic is authored: every placement of the asset takes it. The 3D View shows it once the layer is repacked.");
    if (shownRows == 0) {
        return;
    }
    int columns = 4;
    auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV;
    if (!ImGui::BeginTable(streaming ? "streamingheuristics" : "lodheuristics", columns, flags)) {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Root", ImGuiTableColumnFlags_WidthStretch, 1.4f);
    ImGui::TableSetupColumn("Heuristic", ImGuiTableColumnFlags_WidthStretch, 0.9f);
    ImGui::TableSetupColumn("Values", ImGuiTableColumnFlags_WidthStretch, 2.0f);
    ImGui::TableSetupColumn("Authored in", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableHeadersRow();
    std::string typing;
    for (const auto& heuristic : heuristicsCache) {
        if ((heuristic.domain == "streaming") != streaming) {
            continue;
        }
        ImGui::PushID(heuristic.path.c_str());
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const auto& root = heuristic.root.empty() ? heuristic.path : heuristic.root;
        bool selected = session.selection() == root || session.selection() == heuristic.path;
        if (ImGui::Selectable(root.c_str(), selected, ImGuiSelectableFlags_AllowOverlap)) {
            lastError = session.select(root).value_or("");
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s\nnamed by %s\nClick to select the root.", heuristic.path.c_str(), heuristic.root.empty() ? "no LOD root" : heuristic.root.c_str());
        }
        if (heuristic.placements > 1) {
            ImGui::SameLine();
            ImGui::TextDisabled("x%u", heuristic.placements);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%u placements of one authored heuristic: an edit changes them all", heuristic.placements);
            }
        }
        ImGui::TableNextColumn();
        auto type = heuristic.type == "LODDistanceHeuristic" ? "distance" : "screen size";
        ImGui::Text("%s", type);
        if (!streaming && !heuristic.domain.empty() && heuristic.domain != "imaging") {
            ImGui::SameLine();
            ImGui::TextDisabled("(%s)", heuristic.domain.c_str());
        }
        ImGui::TableNextColumn();
        for (const auto& value : heuristic.values) {
            ImGui::PushID(value.name.c_str());
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", valueLabel(value.name, streaming));
            ImGui::SameLine();
            if (!value.editable) {
                ImGui::TextDisabled("%zu values", value.count);
                ImGui::PopID();
                continue;
            }
            auto key = heuristic.path + " " + value.name;
            auto& text = heuristicText[key];
            if (heuristicTyping != key) {
                copyText(valueText(value.value), text.data(), text.size());
            }
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText("##value", text.data(), text.size(), ImGuiInputTextFlags_EnterReturnsTrue)) {
                auto parsed = value.value.is_string() ? nlohmann::json(std::string(text.data())) : nlohmann::json::parse(text.data(), nullptr, false);
                if (parsed.is_discarded()) {
                    lastError = std::format("{}: not JSON", value.name);
                } else {
                    lastError = session.setAttribute(heuristic.path, value.name, parsed).value_or("");
                }
            }
            if (ImGui::IsItemActive()) {
                typing = key;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s, %s\nEnter authors it in %s at %s", value.name.c_str(), value.type.c_str(), value.layer.c_str(), value.specPath.c_str());
            }
            ImGui::PopID();
        }
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(heuristic.layer.c_str());
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s at %s", heuristic.layer.c_str(), heuristic.specPath.c_str());
        }
        ImGui::PopID();
    }
    heuristicTyping = typing;
    ImGui::EndTable();
}

auto EditorPanes::drawCamera(EditorSession& session, ViewControls& controls) -> void {
    auto view = controls.snapshot();
    if (view.pid == 0) {
        ImGui::TextDisabled("The 3D View's ngen-view isn't attached.");
        return;
    }
    ImGui::TextDisabled("The 3D View's camera (ngen-view %d): the main camera, which LOD, streaming and culling follow.", view.pid);
    if (!view.camera.is_object()) {
        ImGui::TextDisabled("Asking the view for its camera...");
        return;
    }
    std::array<float, 5> pose = {
        view.camera.value("x", 0.0f),
        view.camera.value("y", 0.0f),
        view.camera.value("z", 0.0f),
        view.camera.value("yaw", 0.0f),
        view.camera.value("pitch", 0.0f),
    };
    if (!cameraDragging) {
        cameraEditing = pose;
    }
    bool active = false;
    bool released = false;
    if (uistyle::beginProperties("##camerapose")) {
        uistyle::property("Position");
        ImGui::DragFloat3("##position", cameraEditing.data(), 0.1f);
        active = active || ImGui::IsItemActive();
        released = released || ImGui::IsItemDeactivatedAfterEdit();
        uistyle::property("Yaw, pitch", "Degrees");
        ImGui::DragFloat2("##angles", cameraEditing.data() + 3, 0.5f);
        active = active || ImGui::IsItemActive();
        released = released || ImGui::IsItemDeactivatedAfterEdit();
        uistyle::property("Follow ground", "The camera keeps its height above the ground under it (view.camera.follow)");
        bool follow = view.cvars.is_object() && view.cvars.value("view.camera.follow", false);
        if (uistyle::checkbox("##follow", &follow)) {
            controls.setCvars({{"view.camera.follow", follow}});
        }
        uistyle::property("Debug camera", "A second camera that watches the main one; the main camera's frustum and trail are drawn (tools.debugcamera.on)");
        bool debug = view.cvars.is_object() && view.cvars.value("tools.debugcamera.on", false);
        if (uistyle::checkbox("##debug", &debug)) {
            controls.setCvars({{"tools.debugcamera.on", debug}});
        }
        if (debug) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Place behind main")) {
                controls.call("view.camera.debug", {{"place", true}});
            }
        }
        uistyle::endProperties();
    }
    cameraDragging = active;
    if (released) {
        controls.call("view.camera.set", {{"x", cameraEditing[0]}, {"y", cameraEditing[1]}, {"z", cameraEditing[2]}, {"yaw", cameraEditing[3]}, {"pitch", cameraEditing[4]}});
        cameraDragging = false;
    }
    auto flag = std::format("--camera={},{},{},{},{}", pose[0], pose[1], pose[2], pose[3], pose[4]);
    if (ImGui::SmallButton("Copy as flag")) {
        ImGui::SetClipboardText(flag.c_str());
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", flag.c_str());
    if (ImGui::Button("Frame scene")) {
        controls.call("view.camera.frame", {{"target", "scene"}});
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(session.selection().empty());
    if (ImGui::Button("Frame selected")) {
        controls.call("view.camera.frame", {{"target", session.selection()}});
    }
    ImGui::EndDisabled();

    ImGui::SeparatorText("The scene's cameras");
    if (view.sceneCameras.empty()) {
        ImGui::TextDisabled("The scene authors none.");
    }
    for (const auto& camera : view.sceneCameras) {
        auto path = camera.value("path", std::string());
        ImGui::PushID(path.c_str());
        if (ImGui::SmallButton("Use")) {
            controls.call("view.camera.use", {{"camera", path}});
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(path.c_str());
        ImGui::PopID();
    }

    ImGui::SeparatorText("Bookmarks");
    if (view.bookmarks.empty()) {
        ImGui::TextDisabled("None yet: name the camera's pose and add it.");
    }
    for (const auto& bookmark : view.bookmarks) {
        ImGui::PushID(bookmark.name.c_str());
        if (ImGui::SmallButton("Go")) {
            controls.call("view.camera.bookmark.go", {{"name", bookmark.name}});
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) {
            controls.call("view.camera.bookmark.remove", {{"name", bookmark.name}});
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(bookmark.name.c_str());
        ImGui::PopID();
    }
    ImGui::SetNextItemWidth(200.0f);
    bool entered = ImGui::InputTextWithHint("##bookmark", "name", bookmarkName.data(), bookmarkName.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    ImGui::BeginDisabled(bookmarkName[0] == '\0');
    if ((ImGui::Button("Add current") || entered) && bookmarkName[0] != '\0') {
        controls.call("view.camera.bookmark.add", {{"name", std::string(bookmarkName.data())}});
        bookmarkName[0] = '\0';
    }
    ImGui::EndDisabled();
    if (!view.lastError.empty()) {
        ImGui::TextColored(errorText, "%s", view.lastError.c_str());
    }
}

auto EditorPanes::drawAssets(EditorAssets& assets) -> void {
    auto server = assets.snapshot();
    if (!server.connected) {
        ImGui::TextDisabled("Not connected: %s", server.error.empty() ? "connecting" : server.error.c_str());
        return;
    }
    ImGui::Text("ngen-asset-server, pid %d, port %u", server.pid, (unsigned) server.port);
    if (server.status.is_object()) {
        ImGui::SameLine();
        ImGui::TextDisabled("  %lld packing, %lld queued, %lld clients, %lld packer runs", (long long) server.status.value("tasksRunning", (int64_t) 0), (long long) server.status.value("tasksQueued", (int64_t) 0), (long long) server.status.value("clients", (int64_t) 0), (long long) server.status.value("packerRuns", (int64_t) 0));
    }
    if (!ImGui::BeginTabBar("##assettabs")) {
        return;
    }
    auto tab = [&](const char* name) -> bool {
        if (!ImGui::BeginTabItem(name)) {
            return false;
        }
        assetsTab = name;
        return true;
    };
    auto repackButton = [&](const std::string& id) {
        if (ImGui::SmallButton("Repack")) {
            lastError = assets.repack({id}).value_or("");
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Pack %s again, though its cache is up to date; every client holding it is sent it if it changed", id.c_str());
        }
    };
    if (tab("Packing")) {
        const auto& packs = server.packs;
        if (!packs.is_object()) {
            ImGui::TextDisabled("Asking the server for its pack tasks...");
        } else {
            ImGui::TextDisabled("%lld packed, %lld failed, %lld answered from the cache since it started", (long long) packs.value("packed", (int64_t) 0), (long long) packs.value("failed", (int64_t) 0), (long long) packs.value("upToDate", (int64_t) 0));
            auto table = [&](const char* id, const nlohmann::json& rows, bool finished) {
                if (!ImGui::BeginTable(id, 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV)) {
                    return;
                }
                ImGui::TableSetupColumn("Asset", ImGuiTableColumnFlags_WidthStretch, 2.5f);
                ImGui::TableSetupColumn("Packer", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn(finished ? "Queued at" : "State", ImGuiTableColumnFlags_WidthStretch, 0.8f);
                ImGui::TableSetupColumn("ms", ImGuiTableColumnFlags_WidthStretch, 0.5f);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 1.5f);
                ImGui::TableHeadersRow();
                // The newest finished first.
                std::vector<nlohmann::json> ordered(rows.begin(), rows.end());
                if (finished) {
                    std::reverse(ordered.begin(), ordered.end());
                }
                for (const auto& row : ordered) {
                    auto asset = row.value("asset", std::string());
                    if (assetFilter[0] != '\0' && asset.find(assetFilter.data()) == std::string::npos) {
                        continue;
                    }
                    ImGui::PushID(asset.c_str());
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(asset.c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(row.value("packer", std::string()).c_str());
                    ImGui::TableNextColumn();
                    if (finished) {
                        ImGui::TextUnformatted(clockText((uint64_t) row.value("queuedUnixMs", (int64_t) 0) * 1000000ull).c_str());
                    } else {
                        ImGui::Text("%s%s", row.value("state", std::string()).c_str(), row.value("forced", false) ? ", forced" : "");
                    }
                    ImGui::TableNextColumn();
                    ImGui::Text("%.0f", row.value(row.contains("ms") ? "ms" : "waitedMs", 0.0));
                    ImGui::TableNextColumn();
                    if (finished) {
                        if (!row.value("ok", false)) {
                            ImGui::TextColored(errorText, "failed: %s", row.value("error", std::string()).c_str());
                        } else {
                            ImGui::TextDisabled("packed %s", row.value("hash", std::string()).c_str());
                        }
                        ImGui::SameLine();
                        repackButton(asset);
                    } else if (row.value("waitedMs", 0.0) > 0.0 && row.value("state", std::string()) != "queued") {
                        ImGui::TextDisabled("waited %.0f ms", row.value("waitedMs", 0.0));
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            };
            auto running = packs.value("running", nlohmann::json::array());
            auto queued = packs.value("queued", nlohmann::json::array());
            ImGui::SeparatorText(std::format("Running ({})", running.size()).c_str());
            if (!running.empty()) {
                table("running", running, false);
            }
            ImGui::SeparatorText(std::format("Queued ({})", queued.size()).c_str());
            if (!queued.empty()) {
                table("queued", queued, false);
            }
            auto finished = packs.value("finished", nlohmann::json::array());
            ImGui::SeparatorText(std::format("Packed or failed, newest first ({})", finished.size()).c_str());
            ImGui::SetNextItemWidth(240.0f);
            ImGui::InputTextWithHint("##filter", "filter assets", assetFilter.data(), assetFilter.size());
            table("finished", finished, true);
        }
        ImGui::EndTabItem();
    }
    if (tab("Requests")) {
        const auto& requests = server.requests;
        if (!requests.is_object()) {
            ImGui::TextDisabled("Asking the server for its requests...");
        } else {
            auto rows = [&](const char* id, const nlohmann::json& list) {
                if (!ImGui::BeginTable(id, 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                    return;
                }
                for (const char* name : {"Request", "Client", "Assets", "Sent", "Held", "Failed", "ms"}) {
                    ImGui::TableSetupColumn(name);
                }
                ImGui::TableHeadersRow();
                for (const auto& row : list) {
                    ImGui::TableNextRow();
                    for (const char* key : {"request", "connection", "assets", "sent", "held", "failed", "ms"}) {
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(numberText(row, key).c_str());
                    }
                }
                ImGui::EndTable();
            };
            auto inFlight = requests.value("inFlight", nlohmann::json::array());
            ImGui::SeparatorText(std::format("In flight ({})", inFlight.size()).c_str());
            rows("inflight", inFlight);
            auto finished = requests.value("finished", nlohmann::json::array());
            std::reverse(finished.begin(), finished.end());
            ImGui::SeparatorText(std::format("Finished, newest first ({})", finished.size()).c_str());
            rows("finishedrequests", finished);
        }
        ImGui::EndTabItem();
    }
    if (tab("Cache")) {
        const auto& cache = server.cache;
        if (!cache.is_object()) {
            ImGui::TextDisabled("Asking the server for its cache...");
        } else {
            auto list = cache.value("assets", nlohmann::json::array());
            ImGui::TextDisabled("%zu packed assets in %s", list.size(), cache.value("directory", std::string()).c_str());
            ImGui::SetNextItemWidth(240.0f);
            ImGui::InputTextWithHint("##cachefilter", "filter assets", assetFilter.data(), assetFilter.size());
            if (ImGui::BeginTable("cache", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY)) {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Asset", ImGuiTableColumnFlags_WidthStretch, 2.5f);
                ImGui::TableSetupColumn("Hash", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("Inputs, sub-assets", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.5f);
                ImGui::TableHeadersRow();
                for (const auto& asset : list) {
                    auto id = asset.value("id", std::string());
                    if (assetFilter[0] != '\0' && id.find(assetFilter.data()) == std::string::npos) {
                        continue;
                    }
                    ImGui::PushID(id.c_str());
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    if (ImGui::Selectable(id.c_str(), selectedAsset == id, ImGuiSelectableFlags_AllowOverlap)) {
                        selectedAsset = id;
                    }
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("%s", asset.value("hash", std::string()).c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("%zu, %zu", asset.value("inputs", nlohmann::json::array()).size(), asset.value("subAssets", nlohmann::json::array()).size());
                    if (ImGui::IsItemHovered()) {
                        std::string inputs;
                        for (const auto& input : asset.value("inputs", nlohmann::json::array())) {
                            inputs += input.value("path", std::string()) + "\n";
                        }
                        ImGui::SetTooltip("Inputs:\n%s", inputs.c_str());
                    }
                    ImGui::TableNextColumn();
                    repackButton(id);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}

// The log as one list, newest at the bottom, followed while scrolled to the bottom; filtered by process, severity and text. Under it, a line
// that runs one of the editor's console commands (Up and Down go through the ones run).
auto EditorPanes::drawConsole(appshell::Shell& shell, EditorConsole& console) -> void {
    consoleSeq = console.linesAfter(consoleSeq, consoleLines);
    if (consoleLines.size() > EditorConsole::kept) {
        consoleLines.erase(consoleLines.begin(), consoleLines.begin() + (std::ptrdiff_t) (consoleLines.size() - EditorConsole::kept));
    }
    // A source's checkbox names its process, or says it isn't subscribed; hovering says how many lines came, or why not.
    auto sources = console.sources();
    auto sourceBox = [&](const char* label, const char* kind, bool& shown) {
        const EditorConsole::Source* source = nullptr;
        for (const auto& candidate : sources) {
            if (candidate.kind == kind) {
                source = &candidate;
            }
        }
        std::string text = label;
        if (source != nullptr) {
            text = source->subscribed ? std::format("{} {}##{}", label, source->pid, kind) : std::format("{} (not connected)##{}", label, kind);
        }
        ImGui::Checkbox(text.c_str(), &shown);
        if (ImGui::IsItemHovered() && source != nullptr) {
            if (source->subscribed) {
                ImGui::SetTooltip("%llu lines received from pid %d, port %u", (unsigned long long) source->lines, source->pid, (unsigned) source->port);
            } else {
                ImGui::SetTooltip("%s", source->error.empty() ? "connecting" : source->error.c_str());
            }
        }
        ImGui::SameLine();
    };
    sourceBox("editor", "editor", consoleShowEditor);
    sourceBox("view", "view", consoleShowView);
    sourceBox("asset server", "asset", consoleShowAsset);
    ImGui::SetNextItemWidth(170.0f);
    const char* severities[] = {"everything", "warnings and errors", "errors"};
    ImGui::Combo("##severity", &consoleSeverity, severities, IM_ARRAYSIZE(severities));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("##consolefilter", "filter text, type or name", consoleFilter.data(), consoleFilter.size());
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear")) {
        consoleLines.clear();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Clears the lines shown here; the processes' logs keep theirs");
    }

    std::string_view filter(consoleFilter.data());
    auto shown = [&](const EditorConsole::Line& line) -> bool {
        if (line.source == "editor" && !consoleShowEditor) {
            return false;
        }
        if (line.source == "view" && !consoleShowView) {
            return false;
        }
        if (line.source == "asset" && !consoleShowAsset) {
            return false;
        }
        if (consoleSeverity == 1 && line.severity == "info") {
            return false;
        }
        if (consoleSeverity == 2 && line.severity != "error") {
            return false;
        }
        if (!filter.empty() && line.text.find(filter) == std::string::npos && line.type.find(filter) == std::string::npos && line.name.find(filter) == std::string::npos) {
            return false;
        }
        return true;
    };
    std::vector<const EditorConsole::Line*> rows;
    rows.reserve(consoleLines.size());
    for (const auto& line : consoleLines) {
        if (shown(line)) {
            rows.push_back(&line);
        }
    }

    float inputHeight = ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginChild("##consolelines", ImVec2(0.0f, -inputHeight), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        bool atBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2.0f;
        ImGuiListClipper clipper;
        clipper.Begin((int) rows.size());
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++) {
                const auto& line = *rows[(size_t) i];
                ImGui::TextDisabled("%s", eventClockText(line.tsNs).c_str());
                ImGui::SameLine();
                auto from = line.pid != 0 ? std::format("{} {}", line.source, line.pid) : line.source;
                ImGui::TextColored(line.source == "view" ? ImVec4(0.25f, 0.67f, 0.78f, 1.0f) : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), "%-13s", from.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("%s/%s", line.category.c_str(), line.type.c_str());
                ImGui::SameLine();
                const auto& text = line.text.empty() ? line.name : line.text;
                if (line.severity == "error") {
                    ImGui::TextColored(errorText, "%s", text.c_str());
                } else if (line.severity == "warning") {
                    ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "%s", text.c_str());
                } else if (line.type == "ConsoleCommand") {
                    ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.55f, 1.0f), "%s", text.c_str());
                } else {
                    ImGui::TextUnformatted(text.c_str());
                }
                if (ImGui::IsItemHovered() && !line.name.empty()) {
                    ImGui::SetTooltip("%s %s/%s %s", line.severity.c_str(), line.category.c_str(), line.type.c_str(), line.name.c_str());
                }
            }
        }
        if (atBottom || consoleScrollDown) {
            ImGui::SetScrollHereY(1.0f);
            consoleScrollDown = false;
        }
    }
    ImGui::EndChild();

    struct History {
        std::vector<std::string>* commands;
        int* at;
    };
    History history{&consoleHistory, &consoleHistoryAt};
    auto onKey = [](ImGuiInputTextCallbackData* data) -> int {
        auto* from = static_cast<History*>(data->UserData);
        if (data->EventFlag != ImGuiInputTextFlags_CallbackHistory || from->commands->empty()) {
            return 0;
        }
        auto count = (int) from->commands->size();
        if (data->EventKey == ImGuiKey_UpArrow) {
            *from->at = *from->at < 0 ? count - 1 : std::max(0, *from->at - 1);
        } else if (data->EventKey == ImGuiKey_DownArrow) {
            *from->at = *from->at < 0 || *from->at + 1 >= count ? -1 : *from->at + 1;
        }
        data->DeleteChars(0, data->BufTextLen);
        if (*from->at >= 0) {
            data->InsertChars(0, (*from->commands)[(size_t) *from->at].c_str());
        }
        return 0;
    };
    ImGui::SetNextItemWidth(-1.0f);
    bool entered = ImGui::InputTextWithHint("##consoleinput", "a console command, as in a --script line: help lists them", consoleInput.data(), consoleInput.size(), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory, onKey, &history);
    if (entered) {
        std::string line(consoleInput.data());
        if (!line.empty()) {
            console.run(shell.console(), shell.registry(), line);
            if (consoleHistory.empty() || consoleHistory.back() != line) {
                consoleHistory.push_back(line);
            }
            consoleHistoryAt = -1;
            consoleInput[0] = '\0';
            consoleScrollDown = true;
        }
        ImGui::SetKeyboardFocusHere(-1);
    }
}

namespace {

// The view's overlays, as the cvars that switch them, under the heading they are listed by.
struct Overlay {
    const char* heading;
    const char* cvar;
    const char* label;
};

constexpr std::array<Overlay, 21> overlays = {{
    {"Scene", "scene.purposes.guide", "Guides"},
    {"Scene", "scene.purposes.proxy", "Proxies"},
    {"Helpers", "tools.overlay.grid", "Grid"},
    {"Helpers", "tools.overlay.origin", "Origin"},
    {"Helpers", "tools.overlay.gizmos", "Gizmos"},
    {"Helpers", "tools.overlay.lightGizmos", "Light gizmos"},
    {"Helpers", "tools.overlay.selectedAabb", "Selection bounds"},
    {"Helpers", "tools.overlay.aabbs", "Every instance's bounds"},
    {"Helpers", "tools.overlay.culled", "Cull results"},
    {"Helpers", "tools.overlay.cascadeFrusta", "Cascade frusta"},
    {"LOD", "tools.lod.labels", "Labels"},
    {"LOD", "tools.lod.gizmo", "Selected root's heuristic"},
    {"LOD", "tools.lod.gizmoAll", "Every root's heuristic"},
    {"LOD", "tools.lod.popFlash", "Flash on level change"},
    {"Streaming", "tools.streaming.bounds", "Bounds"},
    {"Streaming", "tools.streaming.rings", "Selected root's radii"},
    {"Streaming", "tools.streaming.ringsAll", "Every root's radii"},
    {"Streaming", "tools.streaming.labels", "Labels"},
    {"Frame", "ui.overlay.budget", "Frame budget"},
    {"Frame", "render.overlay.buffer", "G-buffer strip"},
    {"Frame", "render.overlay.shadow", "Shadow map strip"},
}};

// A cvar of the view as a menu item that switches it; its description is the tooltip. Nothing when the view has no such cvar.
auto cvarToggle(ViewControls& controls, const ViewControls::State& view, const char* name, const char* label) -> void {
    if (!view.cvarInfo.contains(name)) {
        return;
    }
    auto value = view.cvars.value(name, nlohmann::json());
    bool on = value.is_boolean() && value.get<bool>();
    // Labels repeat under different headings (LOD's and Streaming's Labels): the ID is the cvar's name.
    auto item = std::format("{}##{}", label, name);
    if (ImGui::MenuItem(item.c_str(), nullptr, on)) {
        controls.setCvars({{name, !on}});
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s (%s)", view.cvarInfo[name].value("description", std::string()).c_str(), name);
    }
}

// An enum cvar of the view as radio items, one per choice.
auto cvarChoices(ViewControls& controls, const ViewControls::State& view, const char* name) -> void {
    if (!view.cvarInfo.contains(name)) {
        ImGui::TextDisabled("The view has no %s.", name);
        return;
    }
    const auto& info = view.cvarInfo[name];
    auto current = view.cvars.value(name, nlohmann::json()).dump();
    auto choices = info.value("choices", nlohmann::json::array());
    auto labels = info.value("labels", nlohmann::json::array());
    for (size_t i = 0; i < choices.size(); i++) {
        const auto& choice = choices[i];
        if (!choice.is_string()) {
            continue;
        }
        // The label a menu shows, the name when the view gives none; the ID is the name.
        auto label = i < labels.size() && labels[i].is_string() ? labels[i].get<std::string>() : choice.get<std::string>();
        auto item = std::format("{}##{}", label, choice.get<std::string>());
        bool on = choice.dump() == current;
        if (ImGui::MenuItem(item.c_str(), nullptr, on)) {
            controls.setCvars({{name, choice}});
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s %s", name, choice.get<std::string>().c_str());
        }
    }
}

// Whether a cvar of the view is not at its default.
auto changed(const ViewControls::State& view, const char* name) -> bool {
    if (!view.cvarInfo.contains(name)) {
        return false;
    }
    return !view.cvarInfo[name].value("isDefault", true);
}

} // namespace

auto EditorPanes::drawViewToolbar(ViewControls& controls) -> void {
    auto view = controls.snapshot();
    // A popup opens under the button that opened it.
    auto underButton = [] {
        ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f), ImGuiCond_Appearing);
    };
    bool anyWindowOpen = std::ranges::any_of(view.windows, [](const ViewControls::Window& window) {
        return window.open;
    });
    if (uiwidgets::iconButton("windows", uiwidgets::Icon::Windows, "The view's windows: its debugging tools, drawn in its frame", anyWindowOpen)) {
        ImGui::OpenPopup("##viewwindows");
    }
    underButton();
    if (ImGui::BeginPopup("##viewwindows")) {
        if (view.windows.empty()) {
            ImGui::TextDisabled("Asking the view for its windows...");
        }
        std::string menu;
        for (const auto& window : view.windows) {
            if (window.menu != menu) {
                menu = window.menu;
                ImGui::SeparatorText(menu.c_str());
            }
            auto item = std::format("{}##{}", window.title, window.name);
            if (ImGui::MenuItem(item.c_str(), nullptr, window.open)) {
                controls.openWindow(window.name, !window.open);
            }
        }
        ImGui::EndPopup();
    }

    ImGui::SameLine();
    bool overlayChanged = std::ranges::any_of(overlays, [&](const Overlay& overlay) {
        return changed(view, overlay.cvar);
    });
    if (uiwidgets::iconButton("overlays", uiwidgets::Icon::Overlays, "What the view draws over the picture: helpers, the LOD and streaming tools' overlays, the frame's strips", overlayChanged)) {
        ImGui::OpenPopup("##viewoverlays");
    }
    underButton();
    if (ImGui::BeginPopup("##viewoverlays")) {
        if (view.cvarInfo.empty()) {
            ImGui::TextDisabled("Asking the view for its settings...");
        }
        std::string heading;
        for (const auto& overlay : overlays) {
            if (heading != overlay.heading) {
                heading = overlay.heading;
                ImGui::SeparatorText(overlay.heading);
            }
            cvarToggle(controls, view, overlay.cvar, overlay.label);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Defaults", nullptr, false, overlayChanged)) {
            auto values = nlohmann::json::object();
            for (const auto& overlay : overlays) {
                if (changed(view, overlay.cvar)) {
                    // Every overlay is a bool; its default comes as text.
                    values[overlay.cvar] = view.cvarInfo[overlay.cvar].value("default", std::string()) == "true";
                }
            }
            controls.setCvars(values);
        }
        ImGui::EndPopup();
    }

    ImGui::SameLine();
    bool shadingChanged = changed(view, "render.view.mode") || changed(view, "render.view.debug");
    if (uiwidgets::iconButton("viewmode", uiwidgets::Icon::ViewMode, "How the view shades the picture: lit, a G-buffer target, a debug view", shadingChanged)) {
        ImGui::OpenPopup("##viewmode");
    }
    underButton();
    if (ImGui::BeginPopup("##viewmode")) {
        ImGui::SeparatorText("View mode");
        cvarChoices(controls, view, "render.view.mode");
        ImGui::SeparatorText("Debug view");
        cvarChoices(controls, view, "render.view.debug");
        ImGui::SeparatorText("Render");
        cvarToggle(controls, view, "render.antialiasing", "Anti-aliasing (FXAA)");
        cvarToggle(controls, view, "render.prepass", "Depth prepass");
        ImGui::EndPopup();
    }
}
