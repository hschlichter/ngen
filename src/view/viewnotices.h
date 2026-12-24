#pragma once

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <string>

// What the view tells those subscribed to its topics (rpc.subscribe on its endpoint): the changes made by its own hand, so a client that
// drives the view (the editor that hosts it) can take them. The view knows nothing of who listens.
// - view.selection.changed {prim}: the selection changed by a pick, a key, the World window or view.pick; not by view.select, whose caller
//   set it, so a client setting the view's selection never hears it back.
// - view.gizmo.released {prim, matrix}: a gizmo drag ended, or view.translate moved a prim, with the prim's new local transform (16 numbers,
//   column-major). The view holds it as its own local opinion until a changed layer of the scene arrives.
class ViewNotices {
public:
    // Sends a topic's notification to its subscribers and says to how many; the endpoint's publish. Unset without an endpoint.
    using Publish = std::function<size_t(const std::string& topic, const nlohmann::json& params)>;

    struct Stats {
        uint64_t selectionsPublished = 0;
        uint64_t releasesPublished = 0;
        uint64_t selectionsByCall = 0; // view.select's, not published
        uint64_t delivered = 0;        // notifications sent, each subscriber counted
    };

    auto setPublish(Publish publish) -> void;
    // Once a frame, on the main thread: publishes the selection when it changed since it was last published or set by a call.
    auto update(const std::string& selectedPath) -> void;
    // view.select set the selection: its caller knows it, so it isn't published.
    auto selectedByCall(const std::string& path) -> void;
    // A gizmo released, or view.translate: the prim's new local transform.
    auto transformReleased(const std::string& path, const glm::mat4& local) -> void;
    auto stats() const -> Stats { return current; }

private:
    Publish publisher;
    Stats current;
    std::string known; // the selection last published or set by a call
};
