// EditorPanes' tool panes: LOD and Streaming (the scene's heuristics, edited as attributes where they are authored), Camera (the hosted view's
// camera, driven over its methods), Assets (the asset server the editor links to) and Console (the log of the editor, its view and the asset
// server, and the editor's console commands); and the 3D View pane's buttons (the view's windows, overlays and view mode).

#include "editorpanes.h"

#include "appshell.h"
#include "editorcommands.h"
#include "editorconsole.h"
#include "editorprocesses.h"
#include "editorsession.h"
#include "icons.h"
#include "logevent.h"
#include "uistyle.h"
#include "viewcontrols.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <map>
#include <unordered_set>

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
    if (bytes < 1024) {
        return std::format("{} B", bytes);
    }
    return std::format("{:.0f} KB", (double) bytes / 1024.0);
}

} // namespace

auto EditorPanes::drawHeuristics(EditorSession& session, bool streaming) -> void {
    if (!session.stage().isOpen()) {
        ImGui::TextDisabled("No scene open.");
        return;
    }
    const auto& heuristicsCache = session.stage().heuristics();
    auto heuristicsMs = session.stage().heuristicsMs();
    std::vector<uint32_t> rows;
    for (uint32_t i = 0; i < (uint32_t) heuristicsCache.size(); i++) {
        if ((heuristicsCache[i].domain == "streaming") == streaming) {
            rows.push_back(i);
        }
    }
    auto shownRows = rows.size();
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
    // Only the rows in sight are drawn (a world has thousands); a row is one line, its values side by side, so every row has one height.
    std::string typing;
    ImGuiListClipper clipper;
    clipper.Begin((int) rows.size(), ImGui::GetFrameHeightWithSpacing());
    // The value being typed into stays drawn when it scrolls out of sight, so it keeps its text.
    auto typingRow = std::find_if(rows.begin(), rows.end(), [&](uint32_t index) {
        return heuristicTyping.starts_with(heuristicsCache[index].path + " ");
    });
    if (typingRow != rows.end()) {
        clipper.IncludeItemByIndex((int) (typingRow - rows.begin()));
    }
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++) {
            const auto& heuristic = heuristicsCache[rows[row]];
            ImGui::PushID(heuristic.path.c_str());
            ImGui::TableNextRow(ImGuiTableRowFlags_None, ImGui::GetFrameHeight());
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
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
            ImGui::AlignTextToFramePadding();
            auto type = heuristic.type == "LODDistanceHeuristic" ? "distance" : "screen size";
            ImGui::Text("%s", type);
            if (!streaming && !heuristic.domain.empty() && heuristic.domain != "imaging") {
                ImGui::SameLine();
                ImGui::TextDisabled("(%s)", heuristic.domain.c_str());
            }
            ImGui::TableNextColumn();
            // The column's width shared by the values, after their labels.
            auto spacing = ImGui::GetStyle().ItemSpacing.x;
            auto labelsWidth = 0.0f;
            for (const auto& value : heuristic.values) {
                labelsWidth += ImGui::CalcTextSize(valueLabel(value.name, streaming)).x + spacing * 2.0f;
            }
            auto valueWidth = heuristic.values.empty() ? 0.0f : std::max(40.0f, (ImGui::GetContentRegionAvail().x - labelsWidth) / (float) heuristic.values.size());
            bool first = true;
            for (const auto& value : heuristic.values) {
                ImGui::PushID(value.name.c_str());
                if (!first) {
                    ImGui::SameLine();
                }
                first = false;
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
                ImGui::SetNextItemWidth(valueWidth);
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
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(heuristic.layer.c_str());
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s at %s", heuristic.layer.c_str(), heuristic.specPath.c_str());
            }
            ImGui::PopID();
        }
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
        ImGui::TextDisabled("The scene authors none: name the 3D View's camera and add it.");
    }
    std::string removing;
    for (const auto& camera : view.sceneCameras) {
        auto path = camera.value("path", std::string());
        ImGui::PushID(path.c_str());
        if (ImGui::SmallButton("Use")) {
            controls.call("view.camera.use", {{"camera", path}});
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) {
            removing = path;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Remove it from the scene's own layers, as an edit (camera.remove); refused for one a reference or payload brings");
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(path.c_str());
        ImGui::PopID();
    }
    if (!removing.empty()) {
        auto error = session.removeCamera(removing);
        cameraMessage = error.value_or(std::string());
        controls.refreshCameras();
    }
    ImGui::SetNextItemWidth(200.0f);
    bool entered = ImGui::InputTextWithHint("##cameraname", "name", cameraName.data(), cameraName.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    ImGui::BeginDisabled(cameraName[0] == '\0');
    if ((ImGui::Button("Add current") || entered) && cameraName[0] != '\0') {
        cameraMessage.clear();
        addCameraAtView(session, controls, std::string(cameraName.data()), [this](const std::expected<std::string, std::string>& added) {
            cameraMessage = added ? std::string() : added.error();
        });
        cameraName[0] = '\0';
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Add the 3D View's camera to the scene as /Cameras/<name>, a Camera prim, as an edit (camera.add)");
    }
    if (!cameraMessage.empty()) {
        ImGui::TextColored(errorText, "%s", cameraMessage.c_str());
    }
    if (!view.lastError.empty()) {
        ImGui::TextColored(errorText, "%s", view.lastError.c_str());
    }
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

namespace {

// A splitter across a pane above the details under its list: a line, brighter while hovered or dragged, with a grip in the middle; dragging
// it up makes the details taller. Sets `wanted` (the details' height) while dragged, and to 0 (their first height) on a double click.
auto detailsSplitter(const char* id, float splitterHeight, float detailsHeight, float detailsMin, float& wanted) -> void {
    auto splitterMin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(ImGui::GetContentRegionAvail().x, splitterHeight));
    bool splitterHovered = ImGui::IsItemHovered();
    bool splitterActive = ImGui::IsItemActive();
    if (splitterHovered || splitterActive) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    }
    if (splitterHovered && !splitterActive) {
        ImGui::SetTooltip("Drag to resize the details; a double click gives them their first height");
    }
    if (splitterActive && ImGui::GetIO().MouseDelta.y != 0.0f) {
        wanted = std::max(detailsMin, detailsHeight - ImGui::GetIO().MouseDelta.y);
    }
    if (splitterHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        wanted = 0.0f;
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
}

// The colour of an asset's step: in progress in the LOD blue (waiting dim), packed and sent green, answered from the cache or held by the
// client grey, failed red, changed on disk and delayed amber.
auto stepColor(const std::string& state) -> ImVec4 {
    if (state == "queued" || state == "waiting") {
        return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    }
    if (state == "checking" || state == "packing" || state == "streaming") {
        return uistyle::lodColor;
    }
    if (state == "packed" || state == "sent") {
        return uistyle::addedColor;
    }
    if (state == "failed") {
        return uistyle::removedColor;
    }
    if (state == "changed" || state == "delayed") {
        return uistyle::changedColor;
    }
    return uistyle::groupColor;
}

auto kindColor(EditorAssets::Kind kind) -> ImVec4 {
    switch (kind) {
        case EditorAssets::Kind::Active:
            return uistyle::lodColor;
        case EditorAssets::Kind::Failed:
            return uistyle::removedColor;
        case EditorAssets::Kind::Changed:
            return uistyle::changedColor;
        case EditorAssets::Kind::Packed:
            return uistyle::addedColor;
        case EditorAssets::Kind::Cached:
            return uistyle::groupColor;
    }
    return uistyle::groupColor;
}

auto kindLabel(EditorAssets::Kind kind) -> const char* {
    switch (kind) {
        case EditorAssets::Kind::Active:
            return "in progress";
        case EditorAssets::Kind::Failed:
            return "failed";
        case EditorAssets::Kind::Changed:
            return "changed";
        case EditorAssets::Kind::Packed:
            return "packed";
        case EditorAssets::Kind::Cached:
            return "from cache";
    }
    return "";
}

auto kindTooltip(EditorAssets::Kind kind) -> const char* {
    switch (kind) {
        case EditorAssets::Kind::Active:
            return "Assets on their way: queued, waiting on the same asset for another request, checking the cache, packing, delayed by the test aid, "
                   "streaming to the client";
        case EditorAssets::Kind::Failed:
            return "Assets whose last pack failed: no rule, no such file, or the packer failed";
        case EditorAssets::Kind::Changed:
            return "Assets whose sources changed on disk since their client received them; the client asks for them again";
        case EditorAssets::Kind::Packed:
            return "Assets a packer ran for at their last request";
        case EditorAssets::Kind::Cached:
            return "Assets the cache answered at their last request: up to date, so no packer ran";
    }
    return "";
}

// How long ago a step was: 0.4 s, 12 s, 3 min, 2 h.
auto agoText(int64_t unixMs) -> std::string {
    auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto seconds = (double) std::max<int64_t>(0, nowMs - unixMs) / 1000.0;
    if (seconds < 10.0) {
        return std::format("{:.1f} s", seconds);
    }
    if (seconds < 60.0) {
        return std::format("{:.0f} s", seconds);
    }
    if (seconds < 3600.0) {
        return std::format("{:.0f} min", seconds / 60.0);
    }
    return std::format("{:.0f} h", seconds / 3600.0);
}

// What a step says besides its state: the packer, the time, the hash, the size, the error, the files changed.
auto stepDetail(const EditorAssets::Step& step) -> std::string {
    const auto& detail = step.detail;
    const auto& state = step.state;
    if (state == "queued") {
        return detail.value("forced", false) ? "forced repack" : "";
    }
    if (state == "waiting") {
        return "on the same asset, already queued for an earlier request";
    }
    if (state == "packing") {
        return std::format("with {}", detail.value("packer", std::string()));
    }
    if (state == "up to date" || state == "packed") {
        return std::format("{:.0f} ms, {}", detail.value("ms", 0.0), detail.value("hash", std::string()));
    }
    if (state == "failed") {
        return detail.value("error", std::string());
    }
    if (state == "delayed") {
        return std::format("answer held {} ms by the test aid", detail.value("ms", 0));
    }
    if (state == "streaming" || state == "sent" || state == "held") {
        auto bytes = detail.value("bytes", (uint64_t) 0);
        return state == "held" ? std::format("the client has it, {}", shortBytes(bytes)) : shortBytes(bytes);
    }
    if (state == "changed") {
        std::string files;
        for (const auto& file : detail.value("files", nlohmann::json::array())) {
            files += (files.empty() ? "" : ", ") + file.get<std::string>();
        }
        return files;
    }
    return "";
}

// An asset id: a sub-asset's file dim before its #path, so the part that differs reads first.
auto assetIdText(const std::string& id) -> void {
    auto hash = id.find('#');
    if (hash == std::string::npos) {
        ImGui::TextUnformatted(id.c_str());
        return;
    }
    ImGui::TextDisabled("%s", id.substr(0, hash).c_str());
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::TextUnformatted(id.c_str() + hash);
}

// A packer's program name from its path.
auto packerName(const std::string& path) -> std::string {
    auto slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

} // namespace

// The asset server's side of every asset, as it happens: what each one asked for is doing now (queued, checking, packing, streaming), what
// its last pack said (packed, from the cache, failed), for which client, its size and how long ago; newest first, a row that just changed
// tinted, the order held while the mouse is over the list. Chips choose the kinds shown; a selected asset's steps are in the details under
// the list. The Cache tab lists the packed assets.
auto EditorPanes::drawAssets(EditorAssets& assets) -> void {
    auto server = assets.snapshot();
    auto shown = assets.shownNow();
    const auto& all = assets.assets();
    float spacing = ImGui::GetStyle().ItemSpacing.x;

    // The server and its clients, on one line.
    if (!server.connected) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(errorText, "No asset server");
        ImGui::SameLine();
        ImGui::TextDisabled("%s", server.error.empty() ? "connecting" : server.error.c_str());
    } else {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(uistyle::instancerColor, "ngen-asset-server");
        ImGui::SameLine();
        ImGui::TextDisabled("%d, port %u", server.pid, (unsigned) server.port);
        if (server.status.is_object()) {
            auto running = server.status.value("tasksRunning", (int64_t) 0);
            auto queued = server.status.value("tasksQueued", (int64_t) 0);
            ImGui::SameLine();
            if (running > 0 || queued > 0) {
                ImGui::TextColored(uistyle::lodColor, "· %lld packing, %lld queued", (long long) running, (long long) queued);
            } else {
                ImGui::TextDisabled("· idle");
            }
            ImGui::SameLine();
            ImGui::TextDisabled("· %lld packer runs", (long long) server.status.value("packerRuns", (int64_t) 0));
        }
        // The clients connected that named themselves: what they received, and what waits to stream to them.
        if (server.clients.is_array()) {
            for (const auto& client : server.clients) {
                auto process = client.value("process", std::string());
                if (process.empty()) {
                    continue;
                }
                auto waiting = client.value("assetsWaiting", (int64_t) 0);
                auto text = waiting > 0 ? std::format("{} {} · {} · {} waiting", process, client.value("pid", 0), client.value("received", (int64_t) 0), waiting) : std::format("{} {} · {}", process, client.value("pid", 0), client.value("received", (int64_t) 0));
                auto tooltip = std::format("{}, pid {}, connection {}: {} assets received; {} waiting to stream, {} queued to send (at most {})",
                                           process,
                                           client.value("pid", 0),
                                           client.value("connection", (int64_t) 0),
                                           client.value("received", (int64_t) 0),
                                           waiting,
                                           shortBytes(client.value("queuedBytes", (uint64_t) 0)),
                                           shortBytes(client.value("peakQueuedBytes", (uint64_t) 0)));
                ImGui::SameLine();
                uistyle::chip(text.c_str(), process == "ngen-view" ? uistyle::hostedAccent() : uistyle::groupColor, tooltip);
            }
        }
    }

    // assets.view may have chosen the tab since the last frame.
    bool tabChanged = shown.tab != assetsTabDrawn;
    if (!ImGui::BeginTabBar("##assettabs")) {
        assets.setShown(shown);
        return;
    }
    auto copyFilter = [&]() {
        if (shown.text != assetFilter.data()) {
            copyText(shown.text, assetFilter.data(), assetFilter.size());
        }
    };
    copyFilter();
    auto filterField = [&]() {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
        if (ImGui::InputTextWithHint("##assetfilter", "filter assets", assetFilter.data(), assetFilter.size())) {
            shown.text = assetFilter.data();
            shown.cacheOffset = 0;
        }
    };
    auto filter = lowered(assetFilter.data());
    auto repackSelected = [&](const std::string& id) {
        lastError = assets.repack({id}).value_or("");
    };
    // A row's menu: repack, copy the id.
    auto rowMenu = [&](const std::string& id) {
        if (ImGui::BeginPopupContextItem("##assetmenu")) {
            if (ImGui::MenuItem("Repack")) {
                repackSelected(id);
            }
            if (ImGui::MenuItem("Copy id")) {
                ImGui::SetClipboardText(id.c_str());
            }
            ImGui::EndPopup();
        }
    };

    // The list's height: what is left above the details while they are open.
    float splitterHeight = std::floor(ImGui::GetFontSize() * 0.5f);
    float itemSpacing = ImGui::GetStyle().ItemSpacing.y;
    float panelPadding = ImGui::GetStyle().WindowPadding.y;
    float stepRow = ImGui::GetTextLineHeight() + 2.0f * ImGui::GetStyle().CellPadding.y;
    float detailsMin = ImGui::GetFrameHeight() + 2.0f * panelPadding;
    float detailsFit = detailsMin + 2.0f * itemSpacing + ImGui::GetTextLineHeight() + 5.0f * stepRow + 2.0f;
    float listMin = 4.0f * ImGui::GetTextLineHeight() + ImGui::GetStyle().ScrollbarSize;
    auto listHeight = [&](float& detailsHeight) -> float {
        float below = ImGui::GetContentRegionAvail().y;
        if (!shown.details) {
            detailsHeight = 0.0f;
            return below;
        }
        float wanted = shown.detailsHeight > 0.0f ? shown.detailsHeight : detailsFit;
        detailsHeight = std::max(detailsMin, std::min(wanted, below - listMin - splitterHeight - 2.0f * itemSpacing));
        return below - detailsHeight - splitterHeight - 2.0f * itemSpacing;
    };

    // The selected asset's details: its steps, and what the cache has of it.
    auto details = [&](float detailsHeight) {
        detailsSplitter("##assetsplitter", splitterHeight, detailsHeight, detailsMin, shown.detailsHeight);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::GetStyleColorVec4(ImGuiCol_Separator));
        ImGui::BeginChild("##assetdetails", ImVec2(0.0f, detailsHeight), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleColor(2);
        float detailsLeft = ImGui::GetCursorPosX();
        auto found = all.find(shown.selected);
        const EditorAssets::Asset* asset = found != all.end() ? &found->second : nullptr;
        ImGui::AlignTextToFramePadding();
        if (shown.selected.empty()) {
            ImGui::TextDisabled("Select an asset for its steps: when it was asked for, by which client, how it was packed and sent");
        } else {
            assetIdText(shown.selected);
            if (asset != nullptr) {
                ImGui::SameLine();
                uistyle::chip(asset->state.c_str(), stepColor(asset->state));
                if (!asset->packer.empty()) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", asset->packer.c_str());
                }
            }
        }
        // At the right: repack, copy the id, close.
        float closeWidth = ImGui::GetTextLineHeight();
        float buttons = shown.selected.empty() ? 0.0f : ImGui::CalcTextSize("Repack").x + ImGui::CalcTextSize("Copy id").x + 4.0f * ImGui::GetStyle().FramePadding.x + 2.0f * spacing;
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), detailsLeft + ImGui::GetContentRegionAvail().x - buttons - closeWidth));
        if (!shown.selected.empty()) {
            if (ImGui::SmallButton("Repack")) {
                repackSelected(shown.selected);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Pack it again, though its cache is up to date; every client holding it is sent it if it changed");
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Copy id")) {
                ImGui::SetClipboardText(shown.selected.c_str());
            }
            ImGui::SameLine();
        }
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetStyle().FramePadding.y);
        if (uiwidgets::smallIconButton("##assetdetailsclose", uiwidgets::Icon::Close, ImGui::GetColorU32(ImGuiCol_TextDisabled), "Close the details; the details button opens them again")) {
            shown.details = false;
        }
        // What the cache has of it, under its name: its packed file's size (the file and its hash in the tooltip) and the files it was packed from.
        if (!shown.selected.empty()) {
            auto primary = shown.selected.substr(0, shown.selected.find('#'));
            const auto* cached = assets.cached(primary);
            if (cached != nullptr) {
                const auto& output = (*cached)["output"];
                ImGui::TextDisabled("%s packed from", shortBytes(output.value("size", (uint64_t) 0)).c_str());
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("The packed file: %s, hash %s", output.value("path", std::string()).c_str(), output.value("hash", std::string()).c_str());
                }
                for (const auto& input : (*cached)["inputs"]) {
                    ImGui::SameLine();
                    ImGui::Text("%s", input.value("path", std::string()).c_str());
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s, hash %s", shortBytes(input.value("size", (uint64_t) 0)).c_str(), input.value("hash", std::string()).c_str());
                    }
                }
            }
        }
        // Its steps, newest first, as the list above is.
        if (!shown.selected.empty() && ImGui::BeginChild("##assetsteps", ImVec2(0.0f, 0.0f))) {
            if (asset != nullptr && ImGui::BeginTable("##steps", 5, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
                ImGui::TableSetupColumn("time", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn("step", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn("client", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn("request", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn("detail", ImGuiTableColumnFlags_WidthStretch);
                for (auto it = asset->steps.rbegin(); it != asset->steps.rend(); ++it) {
                    const auto& step = *it;
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("%s", clockText((uint64_t) step.unixMs * 1000000ull).c_str());
                    ImGui::TableNextColumn();
                    uistyle::chip(step.state.c_str(), stepColor(step.state));
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("%s", step.client.c_str());
                    if (step.pid != 0 && ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s, pid %d", step.client.c_str(), step.pid);
                    }
                    ImGui::TableNextColumn();
                    if (step.request != 0) {
                        ImGui::TextDisabled("request %lld", (long long) step.request);
                    }
                    ImGui::TableNextColumn();
                    auto text = stepDetail(step);
                    if (step.state == "failed") {
                        ImGui::TextColored(errorText, "%s", text.c_str());
                    } else {
                        ImGui::TextUnformatted(text.c_str());
                    }
                }
                ImGui::EndTable();
            } else if (asset == nullptr) {
                ImGui::TextDisabled("Not asked for since the editor connected");
            }
        }
        if (!shown.selected.empty()) {
            ImGui::EndChild();
        }
        ImGui::EndChild();
    };

    if (ImGui::BeginTabItem("Activity", nullptr, tabChanged && shown.tab == "activity" ? ImGuiTabItemFlags_SetSelected : 0)) {
        if (!tabChanged) {
            shown.tab = "activity";
        }
        // The order: newest step first, held while the mouse is over the list so a row doesn't move from under a click; assets new since
        // go on top. Made again only when an asset changed.
        bool orderChanged = false;
        if (assets.generation() != assetOrderGeneration && !assetListHovered) {
            assetOrderGeneration = assets.generation();
            orderChanged = true;
            std::vector<std::pair<int64_t, const std::string*>> bySeq;
            bySeq.reserve(all.size());
            for (const auto& [id, asset] : all) {
                bySeq.push_back({asset.seq, &id});
            }
            std::sort(bySeq.begin(), bySeq.end(), [](const auto& a, const auto& b) {
                return a.first > b.first;
            });
            assetOrder.clear();
            assetOrder.reserve(bySeq.size());
            for (const auto& [seq, id] : bySeq) {
                assetOrder.push_back(*id);
            }
        } else if (assetOrder.size() < all.size()) {
            orderChanged = true;
            std::unordered_set<std::string> listed(assetOrder.begin(), assetOrder.end());
            std::vector<std::string> fresh;
            for (const auto& [id, asset] : all) {
                if (!listed.contains(id)) {
                    fresh.push_back(id);
                }
            }
            std::sort(fresh.begin(), fresh.end(), [&](const std::string& a, const std::string& b) {
                return all.at(a).seq > all.at(b).seq;
            });
            assetOrder.insert(assetOrder.begin(), fresh.begin(), fresh.end());
        }
        // The kinds' counts among the assets the text filter lets through, and the rows the filters let through, kept until either moves.
        std::string kindsShown;
        for (bool on : shown.kinds) {
            kindsShown += on ? '1' : '0';
        }
        auto rowsKey = std::format("{} {} {}", assets.generation(), kindsShown, filter);
        if (orderChanged || rowsKey != assetRowsKey) {
            assetRowsKey = rowsKey;
            assetCounts = {};
            for (const auto& [id, asset] : all) {
                if (filter.empty() || holds(id, filter)) {
                    assetCounts[(size_t) EditorAssets::kindOf(asset)]++;
                }
            }
            assetRows.clear();
            for (const auto& id : assetOrder) {
                auto found = all.find(id);
                if (found == all.end()) {
                    continue;
                }
                if (!shown.kinds[(size_t) EditorAssets::kindOf(found->second)]) {
                    continue;
                }
                if (!filter.empty() && !holds(id, filter)) {
                    continue;
                }
                assetRows.push_back(&id);
            }
        }
        const auto& counts = assetCounts;
        const auto& rows = assetRows;
        for (size_t i = 0; i < EditorAssets::kindCount; i++) {
            auto kind = (EditorAssets::Kind) i;
            auto text = std::format("{} {}", kindLabel(kind), counts[i]);
            if (toggleChip(text.c_str(), kindColor(kind), shown.kinds[i], kindTooltip(kind))) {
                shown.kinds[i] = !shown.kinds[i];
            }
            ImGui::SameLine();
        }
        filterField();
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight()));
        if (uiwidgets::iconButton("##assetdetails", uiwidgets::Icon::Details, "Show the selected asset's steps under the list", shown.details)) {
            shown.details = !shown.details;
        }

        shown.rows = rows.size();

        float detailsHeight = 0.0f;
        float height = listHeight(detailsHeight);
        auto now = std::chrono::steady_clock::now();
        auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
        assetListHovered = false;
        if (ImGui::BeginTable("##assetactivity", 6, flags, ImVec2(0.0f, height))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Asset", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 5.5f);
            ImGui::TableSetupColumn("Last pack", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 7.0f);
            ImGui::TableSetupColumn("Client", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.0f);
            ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.0f);
            ImGui::TableSetupColumn("When", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3.5f);
            ImGui::TableHeadersRow();
            ImGuiListClipper clipper;
            clipper.Begin((int) rows.size());
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++) {
                    const auto& id = *rows[(size_t) i];
                    const auto& asset = all.at(id);
                    ImGui::PushID(id.c_str());
                    ImGui::TableNextRow();
                    // A step in the last second tints the row, fading.
                    auto age = std::chrono::duration<float>(now - asset.heardAt).count();
                    if (age < 1.0f) {
                        auto tint = uistyle::lodColor;
                        tint.w = 0.22f * (1.0f - age);
                        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(tint));
                    }
                    ImGui::TableNextColumn();
                    if (ImGui::Selectable("##row", shown.selected == id, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
                        shown.selected = id;
                        shown.details = true;
                    }
                    rowMenu(id);
                    ImGui::SameLine(0.0f, 0.0f);
                    assetIdText(id);
                    ImGui::TableNextColumn();
                    uistyle::chip(asset.state.c_str(), stepColor(asset.state));
                    ImGui::TableNextColumn();
                    if (asset.outcome == "packed") {
                        // The time of the pack, from its step.
                        double ms = 0.0;
                        for (auto it = asset.steps.rbegin(); it != asset.steps.rend(); ++it) {
                            if (it->state == "packed") {
                                ms = it->detail.value("ms", 0.0);
                                break;
                            }
                        }
                        ImGui::TextColored(uistyle::addedColor, "packed %.0f ms", ms);
                    } else if (asset.outcome == "failed") {
                        ImGui::TextColored(errorText, "failed");
                    } else if (asset.outcome == "up to date") {
                        ImGui::TextDisabled("from cache");
                    }
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("%s", asset.client.c_str());
                    if (asset.pid != 0 && ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s, pid %d", asset.client.c_str(), asset.pid);
                    }
                    ImGui::TableNextColumn();
                    if (asset.bytes > 0) {
                        ImGui::TextDisabled("%s", shortBytes(asset.bytes).c_str());
                    }
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("%s", agoText(asset.unixMs).c_str());
                    ImGui::PopID();
                }
            }
            if (rows.empty()) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (all.empty()) {
                    ImGui::TextDisabled("No asset asked for since the editor connected; the 3D View's view asks for its scene's as it loads");
                } else {
                    ImGui::TextDisabled("No asset the chips and the filter let through");
                }
            }
            assetListHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
            ImGui::EndTable();
        }
        if (shown.details) {
            details(detailsHeight);
        }
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Cache", nullptr, tabChanged && shown.tab == "cache" ? ImGuiTabItemFlags_SetSelected : 0)) {
        if (!tabChanged) {
            shown.tab = "cache";
        }
        // A page of the cache, as asset.cache answers it: the server filters by the text and sorts by id, as a cache of a large world holds
        // hundreds of thousands of packed files.
        const auto& page = assets.cachePage();
        auto cacheError = assets.cacheError();
        if (!page.is_object() || !page.contains("entries") || !page["entries"].is_array()) {
            if (cacheError.empty()) {
                ImGui::TextDisabled("Asking the server for its cache...");
            } else {
                ImGui::TextColored(errorText, "The asset server failed the cache: %s; asked again in 30 s", cacheError.c_str());
            }
        } else {
            const auto& list = page["entries"];
            auto matched = page.value("matched", (size_t) 0);
            auto total = page.value("total", (size_t) 0);
            auto offset = page.value("offset", (size_t) 0);
            filterField();
            ImGui::SameLine();
            if (list.empty()) {
                ImGui::TextDisabled("%zu of %zu packed files in %s", matched, total, page.value("directory", std::string()).c_str());
            } else {
                ImGui::TextDisabled("%zu to %zu of %zu", offset + 1, offset + list.size(), matched);
                if (matched != total) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(of %zu)", total);
                }
                ImGui::SameLine();
                ImGui::TextDisabled("packed files in %s", page.value("directory", std::string()).c_str());
            }
            if (matched > EditorAssets::cachePageSize) {
                ImGui::SameLine();
                ImGui::BeginDisabled(shown.cacheOffset == 0);
                if (ImGui::SmallButton("Previous")) {
                    shown.cacheOffset = shown.cacheOffset > EditorAssets::cachePageSize ? shown.cacheOffset - EditorAssets::cachePageSize : 0;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(shown.cacheOffset + EditorAssets::cachePageSize >= matched);
                if (ImGui::SmallButton("Next")) {
                    shown.cacheOffset += EditorAssets::cachePageSize;
                }
                ImGui::EndDisabled();
            }
            if (!cacheError.empty()) {
                ImGui::SameLine();
                ImGui::TextColored(errorText, "failed: %s", cacheError.c_str());
            }
            std::vector<const nlohmann::json*> rows;
            for (const auto& entry : list) {
                rows.push_back(&entry);
            }
            float detailsHeight = 0.0f;
            float height = listHeight(detailsHeight);
            auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
            if (ImGui::BeginTable("##assetcache", 5, flags, ImVec2(0.0f, height))) {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Asset", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Packer", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 7.0f);
                ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.0f);
                ImGui::TableSetupColumn("Inputs", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3.5f);
                ImGui::TableSetupColumn("Sub-assets", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 5.0f);
                ImGui::TableHeadersRow();
                ImGuiListClipper clipper;
                clipper.Begin((int) rows.size());
                while (clipper.Step()) {
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++) {
                        const auto& entry = *rows[(size_t) i];
                        auto id = entry.value("id", std::string());
                        ImGui::PushID(id.c_str());
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        if (ImGui::Selectable("##row", shown.selected == id, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
                            shown.selected = id;
                            shown.details = true;
                        }
                        rowMenu(id);
                        ImGui::SameLine(0.0f, 0.0f);
                        assetIdText(id);
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled("%s", packerName(entry["packer"].value("path", std::string())).c_str());
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled("%s", shortBytes(entry["output"].value("size", (uint64_t) 0)).c_str());
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled("%zu", entry.contains("inputs") ? entry["inputs"].size() : (size_t) 0);
                        ImGui::TableNextColumn();
                        auto subAssets = entry.value("subAssetCount", (size_t) 0);
                        if (subAssets > 0) {
                            ImGui::TextDisabled("%zu", subAssets);
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndTable();
            }
            if (shown.details) {
                details(detailsHeight);
            }
        }
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    assetsTabDrawn = shown.tab;
    assets.setShown(shown);
}

namespace {

// A minute of a rate as a small line graph, scaled to at least 100%, with its value after it.
auto rateGraph(const char* id, const std::array<float, procstat::Watch::historyLength>& history, float value, ImVec4 color) -> void {
    float top = 100.0f;
    for (auto sample : history) {
        top = std::max(top, sample);
    }
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_PlotLines, color);
    ImGui::PlotLines(id, history.data(), (int) history.size(), 0, nullptr, 0.0f, top, ImVec2(ImGui::GetFontSize() * 3.5f, ImGui::GetTextLineHeight()));
    ImGui::PopStyleColor(2);
    ImGui::SameLine();
    ImGui::Text("%.0f%%", value);
}

// How long a process has run: 45 s, 12 min, 3 h 20 min.
auto uptimeText(double seconds) -> std::string {
    if (seconds < 60.0) {
        return std::format("{:.0f} s", seconds);
    }
    if (seconds < 3600.0) {
        return std::format("{:.0f} min", seconds / 60.0);
    }
    return std::format("{} h {} min", (int) (seconds / 3600.0), (int) std::fmod(seconds / 60.0, 60.0));
}

} // namespace

// The processes the editor works with, one row each: its kind in its colour (the view teal, the asset server violet), pid, label, state,
// uptime, CPU % and GPU % with a minute's graph each (one core is 100%), resident memory and GPU memory. The editor, its view and the asset
// server are listed whether they run or not; the asset server's packers sit under it while they run. Above, the machine's line.
auto EditorPanes::drawProcesses(const EditorProcesses& processes, bool editorIdle, bool viewIdle) -> void {
    const auto& watch = processes.watch();
    const auto& machine = watch.machine();
    auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();

    // The machine: CPU as cores' worth, memory, the GPU.
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("CPU");
    ImGui::SameLine();
    ImGui::Text("%.1f of %u cores", watch.machineCpuPercent() / 100.0f, machine.cores);
    ImGui::SameLine();
    ImGui::TextDisabled("· memory");
    ImGui::SameLine();
    ImGui::Text("%s of %s", shortBytes(machine.memoryTotalBytes - std::min(machine.memoryTotalBytes, machine.memoryAvailableBytes)).c_str(), shortBytes(machine.memoryTotalBytes).c_str());
    if (machine.gpu) {
        ImGui::SameLine();
        ImGui::TextDisabled("· GPU");
        ImGui::SameLine();
        ImGui::Text("%u%%", machine.gpuBusyPercent);
        ImGui::SameLine();
        ImGui::TextDisabled("· VRAM");
        ImGui::SameLine();
        ImGui::Text("%s of %s", shortBytes(machine.vramUsedBytes).c_str(), shortBytes(machine.vramTotalBytes).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("· GTT");
        ImGui::SameLine();
        ImGui::Text("%s of %s", shortBytes(machine.gttUsedBytes).c_str(), shortBytes(machine.gttTotalBytes).c_str());
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("GTT: system memory the GPU has mapped. On an APU, VRAM is the carve-out of system memory set aside for the GPU");
        }
    }

    auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("##processes", 8, flags)) {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Process", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("PID", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3.5f);
    ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 7.5f);
    ImGui::TableSetupColumn("Up", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 3.5f);
    ImGui::TableSetupColumn("CPU", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.5f);
    ImGui::TableSetupColumn("Memory", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.0f);
    ImGui::TableSetupColumn("GPU", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.5f);
    ImGui::TableSetupColumn("GPU memory", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 5.0f);
    ImGui::TableHeadersRow();
    for (const auto& process : processes.processes()) {
        bool running = process.pid != 0;
        const auto* row = running ? watch.row(process.pid) : nullptr;
        ImGui::PushID(process.kind.c_str());
        ImGui::PushID(process.pid);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        // The view's row focuses the 3D View; the asset server's opens Assets.
        if (ImGui::Selectable("##row", false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
            if (process.kind == "view") {
                ImGui::SetWindowFocus("3D View");
            } else if (process.kind == "asset") {
                assetsWanted = true;
            }
        }
        if (running && ImGui::BeginPopupContextItem("##processmenu")) {
            if (ImGui::MenuItem("Copy pid")) {
                ImGui::SetClipboardText(std::to_string(process.pid).c_str());
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine(0.0f, 0.0f);
        bool child = process.kind == "packer";
        if (child) {
            ImGui::Indent(ImGui::GetFontSize());
        }
        auto color = processColor(child ? "asset" : process.kind);
        if (!running) {
            color = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        }
        // The program as its process is named: ngen-view, ngen-asset-server, a packer's program.
        auto name = child ? process.program : (process.kind == "asset" ? std::string("ngen-asset-server") : "ngen-" + process.kind);
        ImGui::TextColored(color, "%s", name.c_str());
        // The label short (a scene's file name), in full in the tooltip with the asset server's packer runs.
        auto label = process.label;
        if (process.kind == "view" || child) {
            label = std::filesystem::path(process.label).filename().string();
        }
        if (!label.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", label.c_str());
        }
        if (ImGui::IsItemHovered()) {
            std::string tip = name;
            if (!process.label.empty()) {
                tip += "\n" + process.label;
            }
            if (process.kind == "asset" && running) {
                tip += std::format("\n{} packer runs, {:.1f} s of CPU", processes.packerRuns(), processes.packerCpuMs() / 1000.0);
            }
            if (!process.reason.empty()) {
                tip += "\n" + process.reason;
            }
            ImGui::SetTooltip("%s", tip.c_str());
        }
        if (child) {
            ImGui::Unindent(ImGui::GetFontSize());
        }
        ImGui::TableNextColumn();
        if (running) {
            ImGui::TextDisabled("%d", process.pid);
        }
        ImGui::TableNextColumn();
        auto stateColor = process.state == "running" ? uistyle::addedColor : (process.state == "starting" ? uistyle::lodColor : uistyle::removedColor);
        if (process.state == "disconnected") {
            stateColor = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        }
        auto state = child ? std::format("{:.0f} ms", process.runningMs) : process.state;
        uistyle::chip(state.c_str(), stateColor, process.reason.empty() ? std::string_view() : std::string_view(process.reason));
        // The editor and its view idle when nothing holds them active: fewer frames, so less CPU and GPU.
        bool idle = running && ((process.kind == "editor" && editorIdle) || (process.kind == "view" && viewIdle));
        if (idle) {
            ImGui::SameLine();
            auto tooltip = process.kind == "editor" ? "No input, typing, call or new view frame: the editor draws a few frames a second (app.pacing sets how many)"
                                                    : "Nothing holds the view active: it renders once a second (view.fps.idle)";
            uistyle::chip("idle", ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), tooltip);
        }
        ImGui::TableNextColumn();
        if (row != nullptr && row->sample.alive) {
            ImGui::TextDisabled("%s", uptimeText((double) std::max<int64_t>(0, nowMs - row->sample.startedUnixMs) / 1000.0).c_str());
            ImGui::TableNextColumn();
            rateGraph("##cpu", row->cpuHistory, row->cpuPercent, uistyle::lodColor);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(shortBytes(row->sample.residentBytes).c_str());
            ImGui::TableNextColumn();
            if (row->sample.gpu) {
                rateGraph("##gpu", row->gpuHistory, row->gpuPercent, uistyle::hostedAccent());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(shortBytes(row->sample.vramBytes + row->sample.gttBytes).c_str());
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s in VRAM, %s in GTT", shortBytes(row->sample.vramBytes).c_str(), shortBytes(row->sample.gttBytes).c_str());
                }
            } else {
                ImGui::TextDisabled("no GPU");
                ImGui::TableNextColumn();
            }
        } else if (!running && !process.reason.empty()) {
            ImGui::TableSetColumnIndex(4);
            ImGui::TextDisabled("%s", process.reason.c_str());
        }
        ImGui::PopID();
        ImGui::PopID();
    }
    ImGui::EndTable();
}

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
        detailsSplitter("##consolesplitter", splitterHeight, detailsHeight, detailsMin, shown.detailsHeight);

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
    // Idle (nothing holds the view active: no focus, hover, input, call or scene work), the view renders once a second: the line says so in
    // place of the rate. Active, the tooltip names what holds it.
    auto pacing = status.value("pacing", nlohmann::json::object());
    bool idle = pacing.is_object() && pacing.value("state", std::string()) == "idle";
    std::string reasons;
    for (const auto& reason : pacing.value("reasons", nlohmann::json::array())) {
        reasons += reasons.empty() ? "" : ", ";
        reasons += reason.get<std::string>();
    }
    if (idle) {
        sections.push_back({
            .text = "idle",
            .window = "performance",
            .tooltip = "Nothing holds the view active, so it renders once a second (view.fps.idle). Focus or hover the 3D View, or change something, and it "
                       "renders at its full rate. Click for the view's Performance window",
            .color = dim,
        });
    } else {
        sections.push_back({
            .text = std::format("{:.0f} fps  {:.1f} ms", status.value("fps", 0.0), status.value("frameMs", 0.0)),
            .window = "performance",
            .tooltip = std::format("Frames a second, and the CPU's frame time, averaged over the last second. Active for: {}. Click for the view's "
                                   "Performance window: frame times, zones, budgets",
                                   reasons.empty() ? std::string("the last second's reasons") : reasons),
            .color = dim,
        });
    }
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
