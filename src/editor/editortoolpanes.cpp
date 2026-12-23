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

namespace {

const ImVec4 warningText = ImVec4(1.0f, 0.78f, 0.35f, 1.0f);

// The colour a process's lines and its chip are in: the editor's neutral, the hosted view's teal (the colour the 3D View frames it in), the
// asset server's violet.
auto processColor(const std::string& source) -> ImVec4 {
    if (source == "view") {
        return uistyle::hostedAccent();
    }
    if (source == "asset") {
        return uistyle::instancerColor;
    }
    return uistyle::groupColor;
}

auto severityRank(const std::string& severity) -> int {
    if (severity == "error") {
        return 2;
    }
    if (severity == "warning") {
        return 1;
    }
    return 0;
}

// A connection opened or closed to a process's endpoint: a pair of lines for every call an agent makes.
auto isConnectionEvent(const EditorConsole::Line& line) -> bool {
    return line.category == "Engine" && (line.type == "RpcConnected" || line.type == "RpcDisconnected");
}

auto lowered(std::string_view text) -> std::string {
    std::string out(text);
    for (auto& c : out) {
        c = (char) std::tolower((unsigned char) c);
    }
    return out;
}

// Whether `text` holds `needle` (already lower case), case ignored.
auto holds(std::string_view text, std::string_view needle) -> bool {
    auto found = std::search(text.begin(), text.end(), needle.begin(), needle.end(), [](char a, char b) {
        return std::tolower((unsigned char) a) == b;
    });
    return found != text.end();
}

// A command's answer as rows under it: a short JSON object or array on one row as it is, a longer one indented over as many rows as it
// takes; other text broken at spaces into rows of about 100 characters. The first 20 rows, then how many more there are.
auto answerRows(const std::string& text) -> std::vector<std::string> {
    constexpr size_t width = 100;
    constexpr size_t jsonWidth = 60;
    constexpr size_t most = 20;
    std::vector<std::string> rows;
    auto parsed = nlohmann::json::parse(text, nullptr, false);
    if (!parsed.is_discarded() && (parsed.is_object() || parsed.is_array()) && text.size() > jsonWidth) {
        auto pretty = parsed.dump(2);
        size_t start = 0;
        while (start < pretty.size()) {
            auto end = pretty.find('\n', start);
            if (end == std::string::npos) {
                end = pretty.size();
            }
            rows.push_back(pretty.substr(start, end - start));
            start = end + 1;
        }
    } else {
        std::string row;
        size_t start = 0;
        while (start < text.size()) {
            auto end = text.find(' ', start);
            if (end == std::string::npos) {
                end = text.size();
            }
            auto word = text.substr(start, end - start);
            if (!row.empty() && row.size() + 1 + word.size() > width) {
                rows.push_back(row);
                row.clear();
            }
            if (!row.empty()) {
                row += ' ';
            }
            row += word;
            start = end + 1;
        }
        if (!row.empty() || rows.empty()) {
            rows.push_back(row);
        }
    }
    if (rows.size() > most) {
        auto more = rows.size() - most;
        rows.resize(most);
        rows.push_back(std::format("... {} more rows", more));
    }
    return rows;
}

// A log event's time on the wall clock with its date.
auto eventDateText(uint64_t tsNs) -> std::string {
    auto wallNs = (uint64_t) std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto monotonicNs = logging::now();
    auto ago = monotonicNs > tsNs ? monotonicNs - tsNs : 0;
    auto eventNs = wallNs - ago;
    auto seconds = (std::time_t) (eventNs / 1000000000ull);
    std::tm local{};
    localtime_r(&seconds, &local);
    return std::format("{:04}-{:02}-{:02} {}", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, clockText(eventNs));
}

// A chip that switches what a list shows: in its colour while on, dim while off. True when clicked.
auto toggleChip(const char* text, ImVec4 color, bool on, std::string_view tooltip) -> bool {
    uistyle::chip(text, on ? color : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), tooltip);
    if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    return ImGui::IsItemClicked();
}

// The console command names the typed word starts, `help` among them.
auto commandMatches(const std::vector<std::string>& names, std::string_view word) -> std::vector<const std::string*> {
    std::vector<const std::string*> matches;
    for (const auto& name : names) {
        if (name.starts_with(word)) {
            matches.push_back(&name);
        }
    }
    return matches;
}

} // namespace

// The log as one list, newest at the bottom, followed while scrolled to the bottom: a toolbar of chips that choose the processes, severities
// and connection events shown, with their counts, and a text filter; the lines in the monospace font with aligned columns, a command with its
// answer under it; the selected line's details; and a line that runs one of the editor's console commands (Tab completes its name, Up and
// Down go through the ones run).
auto EditorPanes::drawConsole(appshell::Shell& shell, EditorConsole& console) -> void {
    std::vector<EditorConsole::Line> fresh;
    consoleSeq = console.linesAfter(consoleSeq, fresh);
    // The entries in time order, which every process's clock shares: a process subscribed to late sends its earlier lines then, and they go
    // in among the others. An answer joins its command, searched for from the newest.
    for (auto& line : fresh) {
        if (line.answerTo != 0) {
            auto found = std::find_if(consoleEntries.rbegin(), consoleEntries.rend(), [&](const ConsoleEntry& entry) {
                return entry.line.seq == line.answerTo;
            });
            if (found != consoleEntries.rend()) {
                found->answerText = line.text;
                found->answerSeverity = line.severity;
                found->answer = answerRows(line.text);
                continue;
            }
        }
        consoleTypeWidth = std::max(consoleTypeWidth, std::min<size_t>(line.type.size(), 22));
        if (consoleEntries.empty() || consoleEntries.back().line.tsNs <= line.tsNs) {
            consoleEntries.push_back({.line = std::move(line)});
        } else {
            auto at = std::upper_bound(consoleEntries.begin(), consoleEntries.end(), line.tsNs, [](uint64_t tsNs, const ConsoleEntry& entry) {
                return tsNs < entry.line.tsNs;
            });
            consoleEntries.insert(at, {.line = std::move(line)});
        }
    }
    if (consoleEntries.size() > EditorConsole::kept) {
        consoleTrimmed += consoleEntries.size() - EditorConsole::kept;
        consoleEntries.erase(consoleEntries.begin(), consoleEntries.begin() + (std::ptrdiff_t) (consoleEntries.size() - EditorConsole::kept));
    }

    // The rows the filters let through, and the counts the chips show: of the lines of the processes shown.
    // What the pane shows, which console.view may have changed since the last frame.
    auto shown = console.shownNow();
    auto request = console.takeRequest();
    if (request.scrollDown) {
        consoleScrollDown = true;
    }
    if (shown.text != consoleFilter.data()) {
        auto length = std::min(shown.text.size(), consoleFilter.size() - 1);
        std::memcpy(consoleFilter.data(), shown.text.data(), length);
        consoleFilter[length] = '\0';
    }
    auto filter = lowered(consoleFilter.data());
    std::array<uint64_t, 3> severities = {0, 0, 0};
    uint64_t connections = 0;
    consoleRows.clear();
    for (uint32_t i = 0; i < (uint32_t) consoleEntries.size(); i++) {
        const auto& entry = consoleEntries[i];
        const auto& line = entry.line;
        bool processShown = line.source == "view" ? shown.view : (line.source == "asset" ? shown.asset : shown.editor);
        if (!processShown) {
            continue;
        }
        if (isConnectionEvent(line)) {
            connections++;
            if (!shown.connections) {
                continue;
            }
        }
        auto rank = std::max(severityRank(line.severity), severityRank(entry.answerSeverity));
        severities[(size_t) rank]++;
        bool severityShown = rank == 2 ? shown.errors : (rank == 1 ? shown.warnings : shown.info);
        if (!severityShown) {
            continue;
        }
        if (!filter.empty() && !holds(line.text, filter) && !holds(line.type, filter) && !holds(line.name, filter) && !holds(line.category, filter) && !holds(entry.answerText, filter)) {
            continue;
        }
        consoleRows.push_back({.entry = i});
        for (int32_t row = 0; row < (int32_t) entry.answer.size(); row++) {
            consoleRows.push_back({.entry = i, .answerRow = row});
        }
    }

    auto rowsKey = std::format("{}{}{}{}{}{}{} {} {} {}", shown.editor, shown.view, shown.asset, shown.info, shown.warnings, shown.errors, shown.connections, filter, consoleTrimmed, consoleClears);
    // A selection asked for over RPC is scrolled to, and the list stops following.
    bool scrollToSelection = false;
    if (request.select) {
        auto count = (int64_t) consoleRows.size();
        auto row = [&](int64_t at) {
            return std::clamp(at < 0 ? count + 1 + at : at, (int64_t) 1, std::max(count, (int64_t) 1));
        };
        consoleSelection.rowsKey = rowsKey;
        if (request.select->first == 0 || count == 0) {
            consoleSelection.clear();
        } else {
            consoleSelection.select((int32_t) row(request.select->first), (int32_t) row(request.select->second));
            consoleSelection.anchor = (int32_t) consoleSelection.first;
            scrollToSelection = true;
        }
    }

    // The toolbar: the chips flow onto a second line when the pane is narrow; Follow and Clear at the right.
    float frameHeight = ImGui::GetFrameHeight();
    float spacing = ImGui::GetStyle().ItemSpacing.x;
    float buttons = 3.0f * frameHeight + 2.0f * spacing;
    float toolbarLeft = ImGui::GetCursorPosX();
    float toolbarRight = toolbarLeft + ImGui::GetContentRegionAvail().x - buttons - spacing;
    bool firstOnLine = true;
    auto place = [&](float width, bool isChip) {
        if (!firstOnLine) {
            ImGui::SameLine();
            if (ImGui::GetCursorPosX() + width > toolbarRight) {
                ImGui::NewLine();
            }
        }
        firstOnLine = false;
        if (isChip) {
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetStyle().FramePadding.y);
        }
    };
    auto sources = console.sources();
    auto processChip = [&](const char* kind, const char* label, bool& on) {
        const EditorConsole::Source* source = nullptr;
        for (const auto& candidate : sources) {
            if (candidate.kind == kind) {
                source = &candidate;
            }
        }
        std::string text = label;
        std::string tooltip = std::format("The {}'s lines: a click hides them, or shows them again", label);
        if (source != nullptr && source->subscribed) {
            text = std::format("{} {}", label, source->pid);
            tooltip = std::format("{} lines received from pid {}, port {}. A click hides them, or shows them again", source->lines, source->pid, source->port);
        } else if (source != nullptr) {
            text = std::format("{} (not connected)", label);
            tooltip = source->error.empty() ? std::string("connecting") : source->error;
        }
        place(uistyle::chipWidth(text.c_str()), true);
        auto color = processColor(kind);
        if (source != nullptr && !source->subscribed) {
            color = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        }
        if (toggleChip(text.c_str(), color, on, tooltip)) {
            on = !on;
        }
    };
    processChip("editor", "editor", shown.editor);
    processChip("view", "view", shown.view);
    processChip("asset", "asset server", shown.asset);
    auto severityChip = [&](uint64_t count, const char* one, const char* many, ImVec4 color, bool& on, const char* what) {
        auto text = std::format("{} {}", count, count == 1 ? one : many);
        place(uistyle::chipWidth(text.c_str()), true);
        if (toggleChip(text.c_str(), color, on, std::format("{} of the processes shown: a click hides them, or shows them again", what))) {
            on = !on;
        }
    };
    severityChip(severities[0], "info", "info", ImGui::GetStyleColorVec4(ImGuiCol_Text), shown.info, "Lines that narrate the flow");
    severityChip(severities[1], "warning", "warnings", warningText, shown.warnings, "Something that went wrong and was worked around");
    severityChip(severities[2], "error", "errors", errorText, shown.errors, "Something that failed");
    {
        auto text = std::format("{} {}", connections, connections == 1 ? "connection" : "connections");
        place(uistyle::chipWidth(text.c_str()), true);
        if (toggleChip(text.c_str(), uistyle::lodColor, shown.connections, "RpcConnected and RpcDisconnected: a line each time a connection to one of these processes opens or closes, as every call an agent makes does. Hidden unless on; the rpc record lists the connections")) {
            shown.connections = !shown.connections;
        }
    }
    float filterWidth = ImGui::GetFontSize() * 9.0f;
    place(filterWidth, false);
    ImGui::SetNextItemWidth(filterWidth);
    ImGui::InputTextWithHint("##consolefilter", "filter: text, type, name", consoleFilter.data(), consoleFilter.size());
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Shows the lines whose text, category, type, name or answer holds this, case ignored");
    }
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), toolbarRight + spacing));
    if (uiwidgets::iconButton("##details", uiwidgets::Icon::Details, shown.details ? "Close the details under the list" : "Show the selected line's details under the list", shown.details)) {
        shown.details = !shown.details;
    }
    ImGui::SameLine();
    if (uiwidgets::iconButton("##follow", uiwidgets::Icon::Follow, shown.follow ? "Following the newest line: scroll up to stop" : "Go to the newest line and follow it", shown.follow)) {
        consoleScrollDown = true;
    }
    ImGui::SameLine();
    if (uiwidgets::iconButton("##clear", uiwidgets::Icon::Clear, "Clear the lines shown here; the processes' logs keep theirs")) {
        consoleEntries.clear();
        consoleRows.clear();
        consoleClears++;
    }

    // The selected rows' entries: one entry's details show under the list.
    std::vector<uint32_t> selectedEntries;
    for (auto row = consoleSelection.first; row != 0 && row <= consoleSelection.last && row <= consoleRows.size(); row++) {
        auto entry = consoleRows[row - 1].entry;
        if (selectedEntries.empty() || selectedEntries.back() != entry) {
            selectedEntries.push_back(entry);
        }
    }
    const ConsoleEntry* details = selectedEntries.size() == 1 ? &consoleEntries[selectedEntries.front()] : nullptr;
    // Under the list while open, whether lines are selected or not, so a click never moves the list under the mouse: a splitter, then the
    // details in a framed panel, as tall as the splitter was dragged to, or its header and three fields until it is; the list keeps at least
    // four rows.
    constexpr size_t fieldRowsShown = 3;
    size_t fieldCount = details != nullptr ? details->line.fields.size() : 0;
    float fieldRow = ImGui::GetTextLineHeight() + 2.0f * ImGui::GetStyle().CellPadding.y;
    float itemSpacing = ImGui::GetStyle().ItemSpacing.y;
    float panelPadding = ImGui::GetStyle().WindowPadding.y;
    float inputHeight = ImGui::GetFrameHeightWithSpacing();
    float splitterHeight = std::floor(ImGui::GetFontSize() * 0.5f);
    float detailsMin = ImGui::GetFrameHeight() + 2.0f * panelPadding;
    float detailsFit = detailsMin + itemSpacing + (float) fieldRowsShown * fieldRow + 2.0f;
    float listMin = 4.0f * ImGui::GetTextLineHeight() + ImGui::GetStyle().ScrollbarSize;
    float below = ImGui::GetContentRegionAvail().y - inputHeight;
    bool detailsShown = shown.details;
    float detailsHeight = 0.0f;
    float listHeight = below;
    if (detailsShown) {
        float wanted = shown.detailsHeight > 0.0f ? shown.detailsHeight : detailsFit;
        detailsHeight = std::max(detailsMin, std::min(wanted, below - listMin - splitterHeight - 2.0f * itemSpacing));
        listHeight = below - detailsHeight - splitterHeight - 2.0f * itemSpacing;
    }

    // A row as text, its columns padded as drawn, for a copy.
    auto rowText = [&](const ConsoleRow& row) -> std::string {
        const auto& entry = consoleEntries[row.entry];
        const auto& line = entry.line;
        auto textColumn = 23 + consoleTypeWidth + 2;
        if (row.answerRow >= 0) {
            return std::string(textColumn + 2, ' ') + entry.answer[(size_t) row.answerRow];
        }
        auto rank = std::max(severityRank(line.severity), severityRank(entry.answerSeverity));
        auto mark = rank == 2 ? "E" : (rank == 1 ? "W" : " ");
        return std::format("{}  {:<6} {} {:<{}}  {}", eventClockText(line.tsNs), line.source, mark, line.type, consoleTypeWidth, line.text.empty() ? line.name : line.text);
    };
    auto entryJson = [&](const ConsoleEntry& entry) -> nlohmann::json {
        const auto& line = entry.line;
        nlohmann::json out = {
            {"ts_ns", line.tsNs},
            {"process", line.source},
            {"pid", line.pid},
            {"severity", line.severity},
            {"category", line.category},
            {"type", line.type},
            {"name", line.name},
            {"text", line.text},
            {"fields", line.fields},
        };
        if (!entry.answerText.empty()) {
            out["answer"] = entry.answerText;
            out["answerSeverity"] = entry.answerSeverity;
        }
        return out;
    };
    auto copied = [&](const std::string& text) {
        ImGui::SetClipboardText(text.c_str());
        consoleCopied = text.substr(0, 4000);
    };
    auto copyRows = [&]() {
        std::string text;
        for (auto row = consoleSelection.first; row != 0 && row <= consoleSelection.last && row <= consoleRows.size(); row++) {
            text += rowText(consoleRows[row - 1]);
            text += '\n';
        }
        copied(text);
    };
    auto copyJson = [&]() {
        std::string text;
        for (auto entry : selectedEntries) {
            text += entryJson(consoleEntries[entry]).dump();
            text += '\n';
        }
        copied(text);
    };
    if (request.copy == "lines") {
        copyRows();
    } else if (request.copy == "json") {
        copyJson();
    }

    if (consoleView.begin("##consolelines", ImVec2(0.0f, std::max(listHeight, 1.0f)))) {
        bool atBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2.0f;
        if (scrollToSelection) {
            consoleView.scrollToRow((float) consoleSelection.first - 3.0f);
            shown.follow = false;
            consoleRowsWhenLeft = consoleRows.size();
        } else if (consoleScrollDown) {
            shown.follow = true;
        } else if (shown.follow && !atBottom) {
            shown.follow = false;
            consoleRowsWhenLeft = consoleRows.size();
        } else if (!shown.follow && atBottom && ImGui::GetScrollY() != consoleScrollY) {
            // Scrolled back down to the newest: follow again. Only a scroll does: a list that stopped following stays put though it is at
            // its bottom.
            shown.follow = true;
        }
        consoleScrollY = ImGui::GetScrollY();
        // Columns in characters: the time, the process, the severity's mark, the type, the text.
        float charWidth = ImGui::CalcTextSize("0").x;
        float processColumn = 14.0f;
        float markColumn = 21.0f;
        float typeColumn = 23.0f;
        float textColumn = typeColumn + (float) consoleTypeWidth + 2.0f;
        auto accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
        auto background = [](uint32_t, ImVec2, ImVec2) {
        };
        auto foreground = [&](uint32_t index, ImVec2 min, ImVec2) {
            const auto& row = consoleRows[index];
            const auto& entry = consoleEntries[row.entry];
            const auto& line = entry.line;
            auto at = [&](float column) {
                ImGui::SetCursorScreenPos(ImVec2(min.x + column * charWidth, min.y));
            };
            if (row.answerRow >= 0) {
                at(textColumn + 2.0f);
                auto color = entry.answerSeverity == "error" ? errorText : ImGui::GetStyleColorVec4(ImGuiCol_Text);
                ImGui::TextColored(color, "%s", entry.answer[(size_t) row.answerRow].c_str());
                return;
            }
            auto* drawList = ImGui::GetWindowDrawList();
            float lineHeight = ImGui::GetTextLineHeight();
            auto markCentre = ImVec2(min.x + (markColumn + 0.5f) * charWidth, min.y + lineHeight * 0.5f);
            float markSize = std::min(charWidth, lineHeight) * 0.45f;
            // A command is marked as its answer is.
            auto rank = std::max(severityRank(line.severity), severityRank(entry.answerSeverity));
            if (rank == 2) {
                drawList->AddCircleFilled(markCentre, markSize, ImGui::GetColorU32(errorText));
            } else if (rank == 1) {
                drawList->AddTriangleFilled(ImVec2(markCentre.x, markCentre.y - markSize), ImVec2(markCentre.x + markSize, markCentre.y + markSize * 0.8f), ImVec2(markCentre.x - markSize, markCentre.y + markSize * 0.8f), ImGui::GetColorU32(warningText));
            }
            ImGui::TextDisabled("%s", eventClockText(line.tsNs).c_str());
            at(processColumn);
            ImGui::TextColored(processColor(line.source), "%s", line.source.c_str());
            at(typeColumn);
            // The type alone: the category is in the details, and the filter matches it.
            auto type = line.type;
            if (type.size() > consoleTypeWidth) {
                type = type.substr(0, consoleTypeWidth - 2) + "..";
            }
            ImGui::TextDisabled("%s", type.c_str());
            at(textColumn);
            const auto& text = line.text.empty() ? line.name : line.text;
            auto color = ImGui::GetStyleColorVec4(ImGuiCol_Text);
            if (line.severity == "error") {
                color = errorText;
            } else if (line.severity == "warning") {
                color = warningText;
            } else if (line.type == "ConsoleCommand") {
                color = accent;
            }
            ImGui::TextColored(color, "%s", text.c_str());
        };
        consoleView.rows((uint32_t) consoleRows.size(), consoleSelection, background, foreground);
        if (shown.follow) {
            ImGui::SetScrollHereY(1.0f);
            consoleScrollDown = false;
        }
        auto copyRequest = consoleView.select(consoleSelection, rowsKey, {.withLocation = "Copy lines", .location = "Copy as JSON"});
        // A click on a row stops following, so new lines don't scroll the list under the mouse while a selection is dragged.
        if (consoleSelection.dragging && shown.follow) {
            shown.follow = false;
            consoleRowsWhenLeft = consoleRows.size();
        }
        if (copyRequest == uiwidgets::CopyRequest::WithLocation) {
            copyRows();
        } else if (copyRequest == uiwidgets::CopyRequest::Location) {
            copyJson();
        }
        // Scrolled up: how many rows came since, over the list's bottom edge; a click goes down to them.
        if (!shown.follow && consoleRows.size() > consoleRowsWhenLeft) {
            auto label = std::format("{} new lines##consolenew", consoleRows.size() - consoleRowsWhenLeft);
            auto size = ImGui::CalcTextSize(label.c_str(), nullptr, true);
            auto padding = ImGui::GetStyle().FramePadding;
            auto windowPos = ImGui::GetWindowPos();
            float width = size.x + 2.0f * padding.x;
            float height = size.y + 2.0f * padding.y;
            ImGui::SetCursorScreenPos(ImVec2(windowPos.x + (ImGui::GetWindowWidth() - width) * 0.5f, windowPos.y + ImGui::GetWindowHeight() - height - 2.0f * padding.y - ImGui::GetStyle().ScrollbarSize));
            if (ImGui::Button(label.c_str())) {
                consoleScrollDown = true;
            }
        }
    }
    consoleView.end();

    if (detailsShown) {
        // The splitter: a line across, brighter while hovered or dragged; dragging it up makes the details taller. A double click gives them
        // their first height again.
        auto splitterMin = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##consolesplitter", ImVec2(ImGui::GetContentRegionAvail().x, splitterHeight));
        bool splitterHovered = ImGui::IsItemHovered();
        bool splitterActive = ImGui::IsItemActive();
        if (splitterHovered || splitterActive) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        }
        if (splitterHovered && !splitterActive) {
            ImGui::SetTooltip("Drag to resize the details; a double click gives them their first height");
        }
        if (splitterActive && ImGui::GetIO().MouseDelta.y != 0.0f) {
            shown.detailsHeight = std::max(detailsMin, detailsHeight - ImGui::GetIO().MouseDelta.y);
        }
        if (splitterHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            shown.detailsHeight = 0.0f;
        }
        auto splitterColor = ImGui::GetColorU32(splitterActive ? ImGuiCol_SeparatorActive : (splitterHovered ? ImGuiCol_SeparatorHovered : ImGuiCol_Separator));
        float splitterY = std::floor(splitterMin.y + splitterHeight * 0.5f);
        float splitterWidth = ImGui::GetItemRectSize().x;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(splitterMin.x, splitterY), ImVec2(splitterMin.x + splitterWidth, splitterY), splitterColor, splitterHovered || splitterActive ? 2.0f : 1.0f);
        // A grip in the middle, in the dim text's colour until hovered: three short pairs of lines.
        auto gripColor = splitterHovered || splitterActive ? splitterColor : ImGui::GetColorU32(ImGuiCol_TextDisabled);
        float gripX = splitterMin.x + splitterWidth * 0.5f;
        for (int i = -1; i <= 1; i++) {
            float x = gripX + (float) i * ImGui::GetFontSize() * 0.35f;
            ImGui::GetWindowDrawList()->AddLine(ImVec2(x - 4.0f, splitterY - 2.0f), ImVec2(x + 4.0f, splitterY - 2.0f), gripColor, 1.0f);
            ImGui::GetWindowDrawList()->AddLine(ImVec2(x - 4.0f, splitterY + 2.0f), ImVec2(x + 4.0f, splitterY + 2.0f), gripColor, 1.0f);
        }

        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::GetStyleColorVec4(ImGuiCol_Separator));
        ImGui::BeginChild("##consoledetails", ImVec2(0.0f, detailsHeight), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleColor(2);
        float detailsLeft = ImGui::GetCursorPosX();
        if (details != nullptr) {
            const auto& line = details->line;
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", eventDateText(line.tsNs).c_str());
            ImGui::SameLine();
            auto from = line.pid != 0 ? std::format("{} {}", line.source, line.pid) : line.source;
            ImGui::TextColored(processColor(line.source), "%s", from.c_str());
            ImGui::SameLine();
            auto severityColor = line.severity == "error" ? errorText : (line.severity == "warning" ? warningText : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextColored(severityColor, "%s", line.severity.c_str());
            ImGui::SameLine();
            ImGui::Text("%s/%s", line.category.c_str(), line.type.c_str());
            if (!line.name.empty()) {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", line.name.c_str());
            }
            if (fieldCount == 0) {
                ImGui::SameLine();
                ImGui::TextDisabled("· no fields");
            }
        } else if (selectedEntries.empty()) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Select a line for its time, process, type and fields; drag or Shift-click for several, Ctrl+C copies them");
        } else {
            ImGui::AlignTextToFramePadding();
            if (consoleSelection.count() == selectedEntries.size()) {
                ImGui::TextDisabled("%zu lines selected", selectedEntries.size());
            } else {
                ImGui::TextDisabled("%u rows of %zu lines selected", consoleSelection.count(), selectedEntries.size());
            }
        }
        // At the right: the copies while lines are selected, and the close button.
        float closeWidth = ImGui::GetTextLineHeight();
        float copyButtons = selectedEntries.empty() ? 0.0f : ImGui::CalcTextSize("Copy lines").x + ImGui::CalcTextSize("Copy as JSON").x + 4.0f * ImGui::GetStyle().FramePadding.x + 2.0f * spacing;
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), detailsLeft + ImGui::GetContentRegionAvail().x - copyButtons - closeWidth));
        if (!selectedEntries.empty()) {
            if (ImGui::SmallButton("Copy lines")) {
                copyRows();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("The selected rows as the list shows them (Ctrl+C)");
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Copy as JSON")) {
                copyJson();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("The selected events, one JSON object a line, as the log streams them, a command's answer with it");
            }
            ImGui::SameLine();
        }
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetStyle().FramePadding.y);
        if (uiwidgets::smallIconButton("##detailsclose", uiwidgets::Icon::Close, ImGui::GetColorU32(ImGuiCol_TextDisabled), "Close the details; the toolbar's details button opens them again")) {
            shown.details = false;
        }
        if (details != nullptr && fieldCount > 0) {
            if (ImGui::BeginChild("##consolefields", ImVec2(0.0f, 0.0f))) {
                if (ImGui::BeginTable("##fields", 2, ImGuiTableFlags_SizingFixedFit)) {
                    ImGui::TableSetupColumn("field", ImGuiTableColumnFlags_WidthFixed);
                    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
                    for (const auto& [key, value] : details->line.fields.items()) {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled("%s", key.c_str());
                        ImGui::TableNextColumn();
                        auto text = value.is_string() ? value.get<std::string>() : value.dump();
                        ImGui::TextUnformatted(text.c_str());
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::EndChild();
        }
        ImGui::EndChild();
    }

    // The command line: a prompt, Tab completing a command's name, Up and Down going through the commands run, Escape clearing it.
    auto names = shell.console().names();
    names.push_back("help");
    std::sort(names.begin(), names.end());
    struct Prompt {
        std::vector<std::string>* commands;
        int* at;
        const std::vector<std::string>* names;
    };
    Prompt prompt{&consoleHistory, &consoleHistoryAt, &names};
    auto onKey = [](ImGuiInputTextCallbackData* data) -> int {
        auto* from = static_cast<Prompt*>(data->UserData);
        if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion) {
            std::string_view text(data->Buf, (size_t) data->BufTextLen);
            auto space = text.find(' ');
            if (space != std::string_view::npos && (int) space < data->CursorPos) {
                return 0;
            }
            auto word = text.substr(0, space == std::string_view::npos ? text.size() : space);
            auto matches = commandMatches(*from->names, word);
            if (matches.empty()) {
                return 0;
            }
            std::string completed = *matches.front();
            for (const auto* match : matches) {
                size_t common = 0;
                while (common < completed.size() && common < match->size() && completed[common] == (*match)[common]) {
                    common++;
                }
                completed.resize(common);
            }
            if (matches.size() == 1 && space == std::string_view::npos) {
                completed += ' ';
            }
            data->DeleteChars(0, (int) word.size());
            data->InsertChars(0, completed.c_str());
            return 0;
        }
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
    auto accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(accent, ">");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    auto flags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_CallbackCompletion | ImGuiInputTextFlags_EscapeClearsAll;
    bool entered = ImGui::InputTextWithHint("##consoleinput", "a console command, as in a --script line: Tab completes its name, help lists them", consoleInput.data(), consoleInput.size(), flags, onKey, &prompt);
    bool typing = ImGui::IsItemActive();
    auto inputMin = ImGui::GetItemRectMin();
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
    // While the command's name is typed, the names it may be with what each does, over the line.
    std::string_view typed(consoleInput.data());
    if (typing && !entered && !typed.empty() && typed.find(' ') == std::string_view::npos) {
        auto matches = commandMatches(names, typed);
        bool exact = matches.size() == 1 && *matches.front() == typed;
        if (!matches.empty() && !exact) {
            constexpr size_t listed = 12;
            ImGui::SetNextWindowPos(ImVec2(inputMin.x, inputMin.y - ImGui::GetStyle().ItemSpacing.y), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
            if (ImGui::BeginTooltip()) {
                for (size_t i = 0; i < matches.size() && i < listed; i++) {
                    const auto& name = *matches[i];
                    ImGui::TextColored(accent, "%s", name.c_str());
                    std::string summary = name == "help" ? std::string("lists the console commands") : std::string();
                    if (const auto* method = shell.registry().find(shell.console().method(name)); method != nullptr) {
                        summary = std::format("{}: {}", method->name, method->summary);
                    }
                    if (!summary.empty()) {
                        ImGui::SameLine();
                        ImGui::TextDisabled("%s", summary.c_str());
                    }
                }
                if (matches.size() > listed) {
                    ImGui::TextDisabled("and %zu more", matches.size() - listed);
                }
                ImGui::TextDisabled("Tab completes");
                ImGui::EndTooltip();
            }
        }
    }

    shown.text = consoleFilter.data();
    shown.lines = consoleRows.size();
    shown.selected = consoleSelection.count();
    shown.selectedEvents = nlohmann::json::array();
    for (size_t i = 0; i < selectedEntries.size() && i < 10; i++) {
        shown.selectedEvents.push_back(entryJson(consoleEntries[selectedEntries[i]]));
    }
    shown.copied = consoleCopied;
    console.setShown(shown);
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

// A count as the view's status bar shows it: 7.5K, 1.20M.
auto shortCount(uint64_t count) -> std::string {
    if (count >= 1'000'000) {
        return std::format("{:.2f}M", (double) count / 1'000'000.0);
    }
    if (count >= 1'000) {
        return std::format("{:.1f}K", (double) count / 1'000.0);
    }
    return std::format("{}", count);
}

auto shortBytes(uint64_t bytes) -> std::string {
    if (bytes >= 1024ull * 1024 * 1024) {
        return std::format("{:.2f} GB", (double) bytes / (1024.0 * 1024.0 * 1024.0));
    }
    if (bytes >= 1024ull * 1024) {
        return std::format("{:.0f} MB", (double) bytes / (1024.0 * 1024.0));
    }
    return std::format("{:.0f} KB", (double) bytes / 1024.0);
}

// A part of the hosted view's status: its text, the view's window that shows it in full, what the window is, and its colour (dim, or a
// warning's).
struct ViewStatusSection {
    std::string text;
    const char* window = nullptr;
    std::string tooltip;
    ImVec4 color;
};

} // namespace

// The hosted view's numbers on the 3D View pane's line, as its own status bar shows them (view.status): the frame rate and time, the GPU's
// time, the triangles, the camera's speed, the memory and the view's assets. Each opens the view's window that shows it in full. They go in
// that order while they fit before `end`; those that don't are listed in the tooltip of a "more" mark.
auto EditorPanes::drawViewStatus(ViewControls& controls, float end) -> void {
    auto view = controls.snapshot();
    if (!view.status.is_object()) {
        return;
    }
    const auto& status = view.status;
    auto dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    std::vector<ViewStatusSection> sections;
    sections.push_back({
        .text = std::format("{:.0f} fps  {:.1f} ms", status.value("fps", 0.0), status.value("frameMs", 0.0)),
        .window = "performance",
        .tooltip = "Frames a second, and the CPU's frame time, averaged over the last second. Click for the view's Performance window: frame times, zones, budgets",
        .color = dim,
    });
    auto gpuMs = status.value("gpuMs", 0.0);
    sections.push_back({
        .text = gpuMs > 0.0 ? std::format("GPU {:.2f} ms", gpuMs) : std::string("GPU -"),
        .window = "performance",
        .tooltip = "The GPU's frame time, averaged over the frames that reported one. Click for the view's Performance window",
        .color = dim,
    });
    sections.push_back({
        .text = std::format("{} / {} tris", shortCount(status.value("trianglesDrawn", (uint64_t) 0)), shortCount(status.value("trianglesScene", (uint64_t) 0))),
        .window = "culling",
        .tooltip = "Triangles drawn after instance and meshlet culling, of every instance's. Click for the view's Culling window",
        .color = dim,
    });
    sections.push_back({
        .text = std::format("{:.1f} m/s", status.value("cameraSpeed", 0.0)),
        .window = "camera",
        .tooltip = "The camera's fly speed. Click for the view's Camera window: the pose, the modes, the debug camera",
        .color = dim,
    });
    sections.push_back({
        .text = std::format("CPU {}  GPU {}", shortBytes(status.value("cpuMemoryBytes", (uint64_t) 0)), shortBytes(status.value("gpuMemoryBytes", (uint64_t) 0))),
        .window = "memory",
        .tooltip = "The view's resident memory, and the device memory it has allocated. Click for the view's Memory window: the heaps and the allocations",
        .color = dim,
    });
    auto assets = status.value("assets", nlohmann::json::object());
    if (!assets.value("connected", false)) {
        sections.push_back({.text = "no asset server", .window = "assets", .tooltip = "The view has no asset server. Click for the view's Assets window", .color = uistyle::removedColor});
    } else {
        auto requested = assets.value("requested", (uint64_t) 0);
        auto inFlight = assets.value("inFlight", (uint64_t) 0);
        auto failed = assets.value("failed", (uint64_t) 0);
        auto text = std::format("{} assets", requested);
        auto color = dim;
        if (inFlight > 0) {
            text += std::format(", {} in flight", inFlight);
            color = uistyle::changedColor;
        }
        if (failed > 0) {
            text += std::format(", {} failed", failed);
            color = uistyle::removedColor;
        }
        auto tooltip = std::format("The view's assets: {} requested, {} packed, {} answered from the cache, {} failed, {} in flight, {} received. Click for the view's Assets window: every asset, its state and timings",
                                   requested,
                                   assets.value("packed", (uint64_t) 0),
                                   assets.value("cached", (uint64_t) 0),
                                   failed,
                                   inFlight,
                                   shortBytes(assets.value("bytes", (uint64_t) 0)));
        sections.push_back({.text = text, .window = "assets", .tooltip = tooltip, .color = color});
    }

    float gap = ImGui::GetStyle().ItemSpacing.x * 2.0f;
    float moreWidth = ImGui::CalcTextSize("...").x + gap;
    ImGui::AlignTextToFramePadding();
    size_t drawn = 0;
    for (size_t i = 0; i < sections.size(); i++) {
        const auto& section = sections[i];
        float width = ImGui::CalcTextSize(section.text.c_str()).x;
        bool last = i + 1 == sections.size();
        float x = ImGui::GetCursorPosX() + gap;
        if (x + width + (last ? 0.0f : moreWidth) > end) {
            break;
        }
        ImGui::SameLine(0.0f, gap);
        ImGui::PushStyleColor(ImGuiCol_Text, section.color);
        // The id stays while the text changes each frame, so a click's press and release land on the same item.
        auto label = std::format("{}###viewstatus{}", section.text, i);
        if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_None, ImVec2(width, 0.0f))) {
            controls.openWindow(section.window, true);
        }
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            ImGui::SetTooltip("%s", section.tooltip.c_str());
        }
        drawn++;
    }
    if (drawn < sections.size()) {
        ImGui::SameLine(0.0f, gap);
        ImGui::TextDisabled("...");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            std::string rest;
            for (size_t i = drawn; i < sections.size(); i++) {
                rest += sections[i].text + "\n";
            }
            ImGui::SetTooltip("Too narrow for:\n%s", rest.c_str());
        }
    }
}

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
