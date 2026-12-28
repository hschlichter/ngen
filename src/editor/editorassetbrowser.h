#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

class ConsoleCommands;
class EditorAssets;
class EditorSession;
class RpcRecords;
class RpcRegistry;

// The Asset Browser pane: the asset catalog the asset server keeps (every file under the roots pack.cpp names, with its type, and each USD
// layer's own facts), as a tree; a file's facts; and Open for a USD layer, which opens it as the editor's scene (EditorSession::open, as
// scene.open does). It reads the catalog on EditorAssets' connection: asset.catalog.dir for each directory open in the tree, asset.catalog.entry
// for the selected file, asset.catalog with a pattern while the filter has text; and, at each asset.catalog.changed, asks for all of them
// again. The answers are read into rows when they arrive, and the tree is drawn as one list of rows, only those in view. Other files are
// shown with their facts only. See src/editor/README.md. On the main thread only: EditorAssets gives the answers there.
class AssetBrowser {
public:
    // Results of the filter shown at most.
    static constexpr size_t filterLimit = 500;

    // Once a frame, on the main thread: takes the catalog's changes and the answers, and, while the pane is shown, asks for the directories
    // open, the selected file and the filter's results that are not current.
    auto update(EditorAssets& assets, bool shown) -> void;
    auto draw(EditorSession& session) -> void;
    // assetbrowser.view's params: select (a file, its folders opened), filter, types (those shown, [] for all). An error for a bad one, and
    // nothing changes.
    auto setView(const nlohmann::json& params) -> std::optional<std::string>;
    // Whether the details under the tree are shown, which the layout file keeps.
    auto detailsOpen() const -> bool { return detailsShown; }
    auto setDetailsOpen(bool open) -> void { detailsShown = open; }
    // The assetbrowser record.
    auto record() const -> nlohmann::json;

private:
    // What is held of one call's answer. It is current when its generation is at least the last change's: a change can be heard before an
    // answer made before it. A call that failed is held as answered, with its error, until the next change.
    struct Held {
        uint64_t answerGeneration = 0;
        bool answered = false;
        bool asking = false;
        std::string error;

        auto current(uint64_t changedGeneration) const -> bool { return answered && answerGeneration >= changedGeneration; }
    };
    // A file and a folder as the tree draws them, read from the answers once when they arrive.
    struct FileRow {
        std::string path;
        std::string name;
        std::string type;
        std::string state; // a USD file's: read, waiting or failed
        std::string error;
        uint64_t size = 0;
    };
    struct FolderRow {
        std::string path;
        std::string name;
        uint64_t files = 0; // under it, at any depth
    };
    struct Directory {
        bool open = false; // drawn open in the tree, or opened to show the selection
        Held listing;      // asset.catalog.dir's answer, as `folders` and `files`
        std::vector<FolderRow> folders;
        std::vector<FileRow> files;
    };
    // One row of the tree this frame: a folder, a file, or a folder's listing not here yet (neither).
    struct Row {
        const FolderRow* folder = nullptr;
        const FileRow* file = nullptr;
        const Held* listing = nullptr; // the listing a placeholder row waits for
        int depth = 0;
    };

    // Selects a file; `reveal` also opens its folders below its root and scrolls the tree to it, for a selection made outside the tree.
    auto select(const std::string& path, bool reveal) -> void;
    // Asks the asset server for one call's answer, unless it is current or asked. `heldNow` finds where the answer goes when it arrives,
    // null when it is no longer wanted; `keep` reads the answer into it.
    auto ask(EditorAssets& assets, Held& held, const std::string& method, const nlohmann::json& params, std::function<Held*()> heldNow, std::function<void(const nlohmann::json&)> keep) -> void;
    static auto fileRowOf(const nlohmann::json& file) -> FileRow;
    auto shownType(const std::string& type) const -> bool;
    // The rows of a directory open in the tree and of the folders open under it, depth first.
    auto addRows(const std::string& path, int depth, std::vector<Row>& rows) const -> void;
    auto drawRow(const Row& row) -> void;
    auto drawDetails(EditorSession& session) -> void;
    // The files a layer names: each a link that selects it, as a selection made outside the tree.
    auto drawLinkList(const char* label, const nlohmann::json& usd, const char* key) -> void;

    uint64_t connectionSeen = 0;
    bool connected = false;
    uint64_t generation = 0;        // the catalog's, as of the last answer or change
    uint64_t changedGeneration = 0; // the last change's: an answer older than it isn't current
    bool walked = false;
    std::map<std::string, Directory> directories; // by path; "" lists the roots
    std::string selected;
    Held entry;                 // asset.catalog.entry's answer for the selected file
    nlohmann::json entryAnswer; // its entry; null until answered or when the catalog doesn't list it
    std::string revealPath;     // a file selected outside the tree whose folders open once the roots are known
    std::string scrollTarget;   // the same file, the tree scrolled to it when its row is drawn; a click in the tree drops it
    std::string filter;
    std::array<char, 256> filterText = {};
    Held matches; // asset.catalog's answer for the filter, as `matchRows`
    std::vector<FileRow> matchRows;
    uint64_t matched = 0;
    std::string matchesFor;
    std::set<std::string> typesSeen;
    std::set<std::string> typesShown; // empty: every type
    bool detailsShown = true;         // the details under the tree, closed by their cross or the details button
    float detailsHeight = 0.0f;       // the details under the tree, as the splitter set it; 0 for their first height
    std::string lastError;            // why the last Open, or the last call, failed
    std::string openRequested;        // Open or a double-click this frame: opened once the frame's rows are drawn
    uint64_t changesHeard = 0;
};

// assetbrowser.view, its console command assetbrowser-view, and the assetbrowser record.
auto registerAssetBrowserCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, AssetBrowser& browser) -> void;
