#include "editorassetbrowser.h"

#include "consolecommands.h"
#include "editorassets.h"
#include "editorsession.h"
#include "editortext.h"
#include "icons.h"
#include "rpcrecords.h"
#include "rpcregistry.h"
#include "uistyle.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <format>

using rpc::Json;

namespace {

// The folder a path is in: "" for a root.
auto parentOf(const std::string& path) -> std::string {
    auto slash = path.rfind('/');
    if (slash == std::string::npos) {
        return {};
    }
    return path.substr(0, slash);
}

auto nameOf(const std::string& path) -> std::string {
    auto slash = path.rfind('/');
    if (slash == std::string::npos) {
        return path;
    }
    return path.substr(slash + 1);
}

auto typeColor(const std::string& type) -> ImVec4 {
    if (type == "usd") {
        return uistyle::instancerColor;
    }
    if (type == "texture" || type == "exr") {
        return uistyle::shadingColor;
    }
    if (type == "shader") {
        return uistyle::lodColor;
    }
    if (type == "none") {
        return uistyle::groupColor;
    }
    return uistyle::geometryColor;
}

auto typeTooltip(const std::string& type) -> std::string {
    if (type == "none") {
        return "Files no pack rule packs (pack.cpp): listed, never asked for";
    }
    return std::format("Files the pack rule {} packs (pack.cpp), by their extension", type);
}

// A layer's doc as a paragraph: a USDA file indents the lines after its first, as the file's layout, not the text's.
auto unindented(const std::string& doc) -> std::string {
    std::string text;
    size_t start = 0;
    while (start <= doc.size()) {
        auto end = doc.find('\n', start);
        if (end == std::string::npos) {
            end = doc.size();
        }
        auto line = std::string_view(doc).substr(start, end - start);
        auto first = line.find_first_not_of(" \t");
        if (first != std::string_view::npos) {
            text += (text.empty() ? "" : " ") + std::string(line.substr(first));
        }
        start = end + 1;
    }
    return text;
}

} // namespace

auto AssetBrowser::ask(EditorAssets& assets, Held& held, const std::string& method, const Json& params, std::function<Held*()> heldNow, std::function<void(const Json&)> keep) -> void {
    if (held.current(changedGeneration) || held.asking) {
        return;
    }
    held.asking = assets.call(method, params, [this, method, heldNow = std::move(heldNow), keep = std::move(keep)](const EditorAssets::Answer& answer) {
        // The Held the answer is for, if it still wants it: a folder still listed, the file still selected, the filter unchanged.
        Held* held = heldNow();
        if (held == nullptr) {
            return;
        }
        held->asking = false;
        held->answered = true;
        if (!answer) {
            // Held until the next change, not asked again at once.
            held->answerGeneration = changedGeneration;
            held->error = answer.error();
            lastError = std::format("the asset server failed {}: {}", method, answer.error());
            return;
        }
        const auto& result = *answer;
        held->error.clear();
        held->answerGeneration = result.value("generation", (uint64_t) 0);
        generation = std::max(generation, held->answerGeneration);
        walked = result.value("walked", walked);
        keep(result);
    });
}

auto AssetBrowser::fileRowOf(const Json& file) -> FileRow {
    FileRow row;
    row.path = file.value("path", std::string());
    row.name = nameOf(row.path);
    row.type = file.value("type", std::string("none"));
    row.state = file.value("state", std::string());
    row.error = file.value("error", std::string());
    row.size = file.value("size", (uint64_t) 0);
    return row;
}

auto AssetBrowser::update(EditorAssets& assets, bool shown) -> void {
    // A connection made since: what is held may be another server's, and the answers asked on the last one won't come.
    auto connectionsNow = assets.connections();
    if (connectionsNow != connectionSeen) {
        connectionSeen = connectionsNow;
        for (auto& [path, directory] : directories) {
            directory.listing = Held{};
        }
        entry = Held{};
        matches = Held{};
        generation = 0;
        changedGeneration = 0;
        walked = false;
    }
    directories.try_emplace("");
    // Any change makes everything held not current: what is shown is asked for again, an answer counting once its generation is the
    // change's or later (a change can be heard before an answer made before it).
    for (const auto& change : assets.takeCatalogChanges()) {
        changesHeard++;
        changedGeneration = std::max(changedGeneration, change.value("generation", (uint64_t) 0));
        generation = std::max(generation, changedGeneration);
        walked = walked || change.value("walked", false);
    }
    // A file selected outside the tree: its folders below its root opened, once the roots are known. A path under no root opens none.
    const auto& roots = directories[""];
    if (!revealPath.empty() && roots.listing.answered) {
        for (const auto& root : roots.folders) {
            if (!revealPath.starts_with(root.path + "/")) {
                continue;
            }
            auto folder = parentOf(revealPath);
            while (folder.size() >= root.path.size()) {
                directories[folder].open = true;
                folder = parentOf(folder);
            }
        }
        revealPath.clear();
    }
    connected = assets.connected();
    if (!shown || !connected) {
        return;
    }
    for (auto& [path, directory] : directories) {
        if (path.empty() || directory.open) {
            auto heldNow = [this, path] {
                auto found = directories.find(path);
                return found != directories.end() ? &found->second.listing : nullptr;
            };
            ask(assets, directory.listing, "asset.catalog.dir", {{"path", path}}, heldNow, [this, path](const Json& result) {
                auto& listed = directories[path];
                listed.folders.clear();
                listed.files.clear();
                for (const auto& folder : result.value("directories", Json::array())) {
                    listed.folders.push_back(FolderRow{.path = folder.value("path", std::string()), .name = folder.value("name", std::string()), .files = folder.value("files", (uint64_t) 0)});
                }
                for (const auto& file : result.value("files", Json::array())) {
                    listed.files.push_back(fileRowOf(file));
                    typesSeen.insert(listed.files.back().type);
                }
            });
        }
    }
    if (!selected.empty()) {
        ask(assets, entry, "asset.catalog.entry", {{"path", selected}}, [this, asked = selected] { return asked == selected ? &entry : nullptr; }, [this](const Json& result) { entryAnswer = result.value("entry", Json(nullptr)); });
    }
    if (!filter.empty()) {
        if (matchesFor != filter) {
            matchesFor = filter;
            matches = Held{};
        }
        // A pattern with a slash is matched against the whole path by the server, one without against the file's name.
        auto heldNow = [this, asked = filter] {
            return asked == matchesFor ? &matches : nullptr;
        };
        ask(assets, matches, "asset.catalog", {{"match", "*" + filter + "*"}, {"limit", filterLimit}}, heldNow, [this](const Json& result) {
            matchRows.clear();
            for (const auto& file : result.value("entries", Json::array())) {
                matchRows.push_back(fileRowOf(file));
                typesSeen.insert(matchRows.back().type);
            }
            matched = result.value("matched", (uint64_t) 0);
        });
    }
}

auto AssetBrowser::select(const std::string& path, bool reveal) -> void {
    if (path != selected) {
        selected = path;
        entry = Held{};
        entryAnswer = nullptr;
    }
    revealPath = reveal ? path : std::string();
    scrollTarget = reveal ? path : std::string();
}

auto AssetBrowser::shownType(const std::string& type) const -> bool {
    return typesShown.empty() || typesShown.contains(type);
}

auto AssetBrowser::setView(const Json& params) -> std::optional<std::string> {
    // The registry has checked the types, and left out a parameter given as null.
    if (params.contains("types")) {
        for (const auto& type : params["types"]) {
            if (!type.is_string()) {
                return std::string("types is a list of type names (usd, texture, none, …); [] shows every type");
            }
        }
    }
    if (params.contains("details")) {
        detailsShown = params["details"].get<bool>();
    }
    if (params.contains("detailsHeight")) {
        detailsHeight = std::max(0.0f, params["detailsHeight"].get<float>());
    }
    if (params.contains("filter")) {
        filter = params["filter"].get<std::string>();
        copyText(filter, filterText);
    }
    if (params.contains("types")) {
        typesShown.clear();
        for (const auto& type : params["types"]) {
            typesShown.insert(type.get<std::string>());
        }
    }
    if (params.contains("select")) {
        select(params["select"].get<std::string>(), true);
    }
    return std::nullopt;
}

auto AssetBrowser::addRows(const std::string& path, int depth, std::vector<Row>& rows) const -> void {
    auto found = directories.find(path);
    if (found == directories.end() || !found->second.listing.answered || !found->second.listing.error.empty()) {
        rows.push_back(Row{.folder = nullptr, .file = nullptr, .listing = found != directories.end() ? &found->second.listing : nullptr, .depth = depth});
        return;
    }
    for (const auto& folder : found->second.folders) {
        rows.push_back(Row{.folder = &folder, .file = nullptr, .listing = nullptr, .depth = depth});
        auto sub = directories.find(folder.path);
        if (sub != directories.end() && sub->second.open) {
            addRows(folder.path, depth + 1, rows);
        }
    }
    for (const auto& file : found->second.files) {
        if (shownType(file.type)) {
            rows.push_back(Row{.folder = nullptr, .file = &file, .listing = nullptr, .depth = depth});
        }
    }
}

auto AssetBrowser::drawRow(const Row& row) -> void {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    float indent = (float) row.depth * ImGui::GetStyle().IndentSpacing;
    if (indent > 0.0f) {
        ImGui::Indent(indent);
    }
    if (row.folder != nullptr) {
        const auto& folder = *row.folder;
        auto& directory = directories[folder.path];
        ImGui::SetNextItemOpen(directory.open, ImGuiCond_Always);
        directory.open = ImGui::TreeNodeEx(folder.path.c_str(), ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_NoTreePushOnOpen, "%s", folder.name.c_str());
        if (ImGui::IsItemClicked()) {
            scrollTarget.clear();
        }
        ImGui::TableSetColumnIndex(2);
        ImGui::TextDisabled("%llu %s", (unsigned long long) folder.files, folder.files == 1 ? "file" : "files");
    } else if (row.file != nullptr) {
        const auto& file = *row.file;
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAllColumns;
        if (file.path == selected) {
            flags |= ImGuiTreeNodeFlags_Selected;
        }
        ImGui::TreeNodeEx(file.path.c_str(), flags, "%s", file.name.c_str());
        if (ImGui::IsItemClicked()) {
            select(file.path, false);
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && file.type == "usd") {
            openRequested = file.path;
        }
        ImGui::TableSetColumnIndex(1);
        uistyle::chip(file.type.c_str(), typeColor(file.type), typeTooltip(file.type));
        if (file.state == "failed") {
            ImGui::SameLine();
            uistyle::chip("unreadable", uistyle::errorColor, file.error.empty() ? std::string("ngen-scanner-usd couldn't read it") : file.error);
        } else if (file.state == "waiting") {
            ImGui::SameLine();
            ImGui::TextDisabled("reading");
        }
        ImGui::TableSetColumnIndex(2);
        ImGui::TextDisabled("%s", shortBytes(file.size).c_str());
    } else if (row.listing != nullptr && !row.listing->error.empty()) {
        ImGui::TextColored(uistyle::errorColor, "can't be listed: %s", row.listing->error.c_str());
    } else {
        ImGui::TextDisabled("listing");
    }
    // Column 0's indent is its own: undone in it.
    ImGui::TableSetColumnIndex(0);
    if (indent > 0.0f) {
        ImGui::Unindent(indent);
    }
}

auto AssetBrowser::drawLinkList(const char* label, const Json& usd, const char* key) -> void {
    auto paths = usd.find(key);
    if (paths == usd.end() || !paths->is_array() || paths->empty()) {
        return;
    }
    uistyle::property(label);
    ImGui::BeginGroup();
    for (const auto& value : *paths) {
        const auto& path = value.get_ref<const std::string&>();
        ImGui::PushID(path.c_str());
        if (ImGui::Selectable(path.c_str(), false)) {
            select(path, true);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Select %s", path.c_str());
        }
        ImGui::PopID();
    }
    ImGui::EndGroup();
}

auto AssetBrowser::drawDetails(EditorSession& session) -> void {
    if (selected.empty()) {
        ImGui::TextDisabled("Select a file for what it is: its type, size and time, and a USD layer's doc, default prim, kind and the files it names");
        return;
    }
    ImGui::TextUnformatted(selected.c_str());
    const auto& file = entryAnswer;
    if (!entry.answered) {
        ImGui::TextDisabled("asking the asset server");
        return;
    }
    if (!file.is_object()) {
        ImGui::TextColored(uistyle::errorColor, "The catalog doesn't list it: not under a root pack.cpp names, left out, or not there");
        return;
    }
    auto type = file.value("type", std::string("none"));
    uistyle::chip(type.c_str(), typeColor(type), typeTooltip(type));
    ImGui::SameLine();
    ImGui::TextDisabled("%s · %s", shortBytes(file.value("size", (uint64_t) 0)).c_str(), dateText((uint64_t) file.value("modifiedNs", (int64_t) 0)).c_str());
    if (type == "usd") {
        ImGui::SameLine();
        ImGui::BeginDisabled(session.stage().busy().has_value());
        if (ImGui::SmallButton("Open")) {
            openRequested = selected;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("Open it as the editor's scene, as File > Open does; a double-click on its row does the same");
        }
    }
    if (file.contains("error")) {
        ImGui::TextColored(uistyle::errorColor, "%s", file.value("error", std::string()).c_str());
    }
    if (file.value("state", std::string()) == "waiting") {
        ImGui::TextDisabled("ngen-scanner-usd hasn't read it yet");
    }
    if (!file.contains("usd")) {
        return;
    }
    const auto& usd = file["usd"];
    auto doc = usd.value("doc", std::string());
    if (!doc.empty()) {
        ImGui::Separator();
        ImGui::TextWrapped("%s", unindented(doc).c_str());
    }
    ImGui::Separator();
    if (uistyle::beginProperties("##browserfacts")) {
        auto text = [](const char* label, const std::string& value, const char* tooltip) {
            uistyle::property(label, tooltip);
            if (value.empty()) {
                ImGui::TextDisabled("not authored");
            } else {
                ImGui::TextUnformatted(value.c_str());
            }
        };
        text("Default prim", usd.value("defaultPrim", std::string()), "The prim a reference to the layer without a prim path brings");
        text("Kind", usd.value("kind", std::string()), "The kind the layer authors on its default prim (component, assembly, group): not what composition gives it");
        text("Up axis", usd.value("upAxis", std::string()), "");
        auto meters = usd.value("metersPerUnit", 0.0);
        text("Meters per unit", meters > 0.0 ? std::format("{}", meters) : std::string(), "");
        drawLinkList("Sublayers", usd, "sublayers");
        drawLinkList("References", usd, "references");
        drawLinkList("Payloads", usd, "payloads");
        uistyle::endProperties();
    }
    for (const auto& warning : usd.value("warnings", Json::array())) {
        ImGui::TextColored(uistyle::changedColor, "%s", warning.get<std::string>().c_str());
    }
}

auto AssetBrowser::draw(EditorSession& session) -> void {
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
    if (ImGui::InputTextWithHint("##browserfilter", "filter by name, * any run", filterText.data(), filterText.size())) {
        filter = filterText.data();
    }
    for (const auto& type : typesSeen) {
        ImGui::SameLine();
        if (uistyle::toggleChip(type.c_str(), typeColor(type), shownType(type), typeTooltip(type) + ": a click hides them, or shows them again")) {
            if (typesShown.empty()) {
                typesShown = typesSeen;
            }
            if (typesShown.contains(type)) {
                typesShown.erase(type);
            } else {
                typesShown.insert(type);
            }
            if (typesShown == typesSeen) {
                typesShown.clear();
            }
        }
    }
    ImGui::SameLine();
    float statusX = ImGui::GetCursorPosX();
    if (!connected) {
        ImGui::TextColored(uistyle::errorColor, "not connected to the asset server");
    } else if (!walked && directories[""].listing.answered && directories[""].folders.empty()) {
        ImGui::TextDisabled("no catalog roots, or the server is still listing them");
    } else {
        ImGui::TextDisabled("catalog generation %llu", (unsigned long long) generation);
    }
    ImGui::SameLine(std::max(statusX, ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight()));
    if (uiwidgets::iconButton("##browserdetailstoggle", uiwidgets::Icon::Details, detailsShown ? "Close the details under the tree" : "Show the selected file's details under the tree", detailsShown)) {
        detailsShown = !detailsShown;
    }
    if (!lastError.empty()) {
        ImGui::TextColored(uistyle::errorColor, "%s", lastError.c_str());
    }

    // The tree over the selected file's details, a splitter between them that resizes the details (the tree keeps four rows).
    float splitterHeight = std::floor(ImGui::GetFontSize() * 0.5f);
    float itemSpacing = ImGui::GetStyle().ItemSpacing.y;
    float detailsMin = ImGui::GetFrameHeight() + 2.0f * ImGui::GetStyle().WindowPadding.y;
    float detailsFirst = ImGui::GetTextLineHeightWithSpacing() * 9.0f + 2.0f * ImGui::GetStyle().WindowPadding.y;
    float treeMin = 4.0f * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().ScrollbarSize;
    float below = ImGui::GetContentRegionAvail().y;
    float wanted = detailsHeight > 0.0f ? detailsHeight : detailsFirst;
    float shownDetailsHeight = std::max(detailsMin, std::min(wanted, below - treeMin - splitterHeight - 2.0f * itemSpacing));
    float treeHeight = detailsShown ? below - shownDetailsHeight - splitterHeight - 2.0f * itemSpacing : below;
    if (uistyle::beginPanel("##browsertree", ImVec2(0.0f, treeHeight))) {
        auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable("##browserfiles", 3, flags)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 0.6f);
            ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 0.25f);
            ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthStretch, 0.15f);
            ImGui::TableHeadersRow();
            // The rows as a flat list, only those in view drawn: a folder may hold thousands of files.
            std::vector<Row> rows;
            if (filter.empty()) {
                addRows("", 0, rows);
            } else if (matches.answered) {
                for (const auto& file : matchRows) {
                    if (shownType(file.type)) {
                        rows.push_back(Row{.folder = nullptr, .file = &file, .listing = nullptr, .depth = 0});
                    }
                }
            }
            int scrollIndex = -1;
            if (!scrollTarget.empty()) {
                auto found = std::ranges::find_if(rows, [this](const Row& row) { return row.file != nullptr && row.file->path == scrollTarget; });
                if (found != rows.end()) {
                    scrollIndex = (int) (found - rows.begin());
                }
            }
            ImGuiListClipper clipper;
            clipper.Begin((int) rows.size());
            if (scrollIndex >= 0) {
                clipper.IncludeItemByIndex(scrollIndex);
            }
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++) {
                    drawRow(rows[(size_t) i]);
                    if (i == scrollIndex) {
                        ImGui::SetScrollHereY(0.5f);
                        scrollTarget.clear();
                    }
                }
            }
            if (!filter.empty() && matched > filterLimit) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextDisabled("the first %zu of %llu files matching", filterLimit, (unsigned long long) matched);
            }
            ImGui::EndTable();
        }
    }
    uistyle::endPanel();
    if (detailsShown) {
        uistyle::detailsSplitter("##browsersplitter", splitterHeight, shownDetailsHeight, detailsMin, detailsHeight);
        if (uistyle::beginPanel("##browserdetails", ImVec2(0.0f, shownDetailsHeight))) {
            // The cross at the panel's top right, over the details' first line.
            auto start = ImGui::GetCursorPos();
            ImGui::SetCursorPos(ImVec2(start.x + ImGui::GetContentRegionAvail().x - ImGui::GetFontSize(), start.y + ImGui::GetStyle().FramePadding.y));
            if (uiwidgets::smallIconButton("##browserdetailsclose", uiwidgets::Icon::Close, ImGui::GetColorU32(ImGuiCol_TextDisabled), "Close the details; the details button opens them again")) {
                detailsShown = false;
            }
            ImGui::SetCursorPos(start);
            drawDetails(session);
        }
        uistyle::endPanel();
    }
    // Opened after the frame's rows: opening changes the stage the other panes read.
    if (!openRequested.empty()) {
        auto error = session.open(openRequested);
        lastError = error.value_or(std::string());
        openRequested.clear();
    }
}

auto AssetBrowser::record() const -> Json {
    auto open = Json::array();
    for (const auto& [path, directory] : directories) {
        if (path.empty() || !directory.open) {
            continue;
        }
        auto item = Json{{"path", path}, {"listed", directory.listing.answered && directory.listing.error.empty()}, {"current", directory.listing.current(changedGeneration)}};
        if (!directory.listing.error.empty()) {
            item["error"] = directory.listing.error;
        }
        open.push_back(item);
    }
    auto entryJson = Json(nullptr);
    if (entry.answered && !entryAnswer.is_object()) {
        entryJson = {{"path", selected}, {"listed", false}};
    } else if (entryAnswer.is_object()) {
        entryJson = {{"path", entryAnswer.value("path", std::string())}, {"type", entryAnswer.value("type", std::string())}, {"listed", true}, {"current", entry.current(changedGeneration)}};
        if (entryAnswer.contains("state")) {
            entryJson["state"] = entryAnswer["state"];
        }
        if (entryAnswer.contains("usd")) {
            entryJson["defaultPrim"] = entryAnswer["usd"].value("defaultPrim", std::string());
            entryJson["kind"] = entryAnswer["usd"].value("kind", std::string());
        }
    }
    auto roots = Json::array();
    auto rootListing = directories.find("");
    if (rootListing != directories.end()) {
        for (const auto& root : rootListing->second.folders) {
            roots.push_back({{"path", root.path}, {"files", root.files}});
        }
    }
    auto out = Json{
        {"connected", connected},
        {"generation", generation},
        {"walked", walked},
        {"changesHeard", changesHeard},
        {"roots", roots},
        {"open", open},
        {"selected", selected},
        {"entry", entryJson},
        {"filter", filter},
        {"typesSeen", typesSeen},
        {"typesShown", typesShown},
        {"details", detailsShown},
        {"detailsHeight", detailsHeight},
    };
    if (!filter.empty() && matches.answered) {
        out["matches"] = {{"matched", matched}, {"listed", matchRows.size()}};
    }
    if (!lastError.empty()) {
        out["error"] = lastError;
    }
    return out;
}

namespace {

auto parseBrowserView(const std::string& args) -> std::expected<Json, std::string> {
    auto params = Json::object();
    for (const auto& [key, value] : ConsoleCommands::items(args)) {
        if (key == "select") {
            params["select"] = value == "none" ? std::string() : value;
        } else if (key == "filter") {
            params["filter"] = value;
        } else if (key == "details") {
            if (value != "on" && value != "off") {
                return std::unexpected(std::format("details={}: on or off", value));
            }
            params["details"] = value == "on";
        } else if (key == "detailsHeight") {
            try {
                params["detailsHeight"] = std::stof(value);
            } catch (const std::exception&) {
                return std::unexpected(std::format("detailsHeight={}: a height in pixels, 0 for the first", value));
            }
        } else if (key == "types") {
            auto types = Json::array();
            size_t start = 0;
            while (start < value.size()) {
                auto comma = value.find(',', start);
                if (comma == std::string::npos) {
                    comma = value.size();
                }
                if (comma > start) {
                    types.push_back(value.substr(start, comma - start));
                }
                start = comma + 1;
            }
            params["types"] = types;
        } else {
            return std::unexpected(std::format("{}: select=<path>, filter=<text>, types=<type,type>, details=on|off or detailsHeight=<pixels>", key));
        }
    }
    return params;
}

} // namespace

auto registerAssetBrowserCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, AssetBrowser& browser) -> void {
    registry.add(
        {
            .name = "assetbrowser.view",
            .summary = "Set what the Asset Browser pane shows, as its filter, chips and rows do: select a file (its folders opened), filter by name, show some types",
            .params = {optionalField("select", RpcType::String, "a file's path (an asset id), whose facts the details show; empty clears"),
                       optionalField("filter", RpcType::String, "a pattern on the files' names ('*' any run, a slash matches the whole path), the matches listed in place of the tree; empty shows the tree"),
                       optionalField("types", RpcType::Array, "the types shown (a pack rule's name, or none); [] shows every type"),
                       optionalField("details", RpcType::Bool, "open the details under the tree, or close them"),
                       optionalField("detailsHeight", RpcType::Float, "the details' height under the tree in pixels, as dragging the splitter sets it; 0 gives them their first height")},
            .result = "the assetbrowser record after the change; the pane asks the asset server for what it lacks while it is open",
        },
        [&browser](const Json& params, RpcResponder responder) {
            if (auto error = browser.setView(params)) {
                responder.fail(rpc::invalidParams, *error);
                return;
            }
            responder.respond(browser.record());
        });
    console.add("assetbrowser-view", "assetbrowser.view", parseBrowserView);
    records.add("assetbrowser",
                "the Asset Browser pane: connected to the asset server, the catalog's generation it has heard of, whether the walk at start finished, the changes "
                "heard; the roots with their files, the folders open and whether each listing is current; the selected file (type, state, default prim, kind), "
                "the filter and its matches, the types seen and shown, whether the details are shown and their height, and its last error",
                [&browser](RpcResponder responder) {
                    responder.respond(browser.record());
                });
}
