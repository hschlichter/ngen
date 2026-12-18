#pragma once

#include "canvasedge.h"
#include "canvasstate.h"
#include "codediff.h"
#include "codeproject.h"
#include "flowlayer.h"

#include <imgui.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

// The canvas: the whole code graph drawn with ImGui's draw lists, dragged and zoomed. What it draws follows the zoom (CanvasState's
// detail): boxes with file miniatures, then file names, then symbols. A selection draws its edges across the canvas. Draws only what is
// on screen. With changes against a base, it marks them: a stripe and line counts on each changed chip, the changed symbols' rows, the
// unchanged dimmed, a class's removed members struck out where they were, and the selection's edges the change added or removed dashed.

auto kindColor(NodeKind kind) -> ImU32;
auto kindColorVec(NodeKind kind) -> ImVec4;

class CodeCanvas {
public:
    // Draws into the current window's remaining area `size` and handles its input. `model` may be null while the first index runs;
    // `changes`, when not null, are the model's changes against a base, marked.
    auto draw(const CodeModel* model, CanvasState& canvas, ImVec2 size, const ChangeSet* changes) -> void;

private:
    auto applyRequests(const CodeModel& model, CanvasState& canvas, ImVec2 size) -> void;
    auto hitTest(const CodeModel& model, float worldX, float worldY) const -> NodeId;

    // The selected class's members, unfolded under its row at Symbols detail: one row each, in the order they are declared. When the class
    // is under its chip's "+N more", the class's own row comes first. With changes, the members only the base had are rows too, each
    // after the member it followed at the base: 0 in `rows`, the base's node in `removed`.
    struct MemberPanel {
        NodeId owner = 0;
        std::vector<NodeId> rows;
        std::vector<NodeId> removed;
        uint32_t more = 0;
        bool ownerRow = false;
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float rowHeight = 0.0f;
        auto bottom() const -> float {
            return y0 + 4.0f + rowHeight * (float) (rows.size() + (more > 0 ? 1 : 0));
        }
    };
    auto updateMemberPanel(const CodeModel& model, const CanvasState& canvas) -> void;
    // The member (or the class) under a world point in the member panel, or 0 when the point is outside it.
    auto memberAt(float worldX, float worldY) const -> NodeId;
    auto frameRect(CanvasState& canvas, ImVec2 size, float x, float y, float width, float height, float maxZoom) -> void;

    // The changes drawn this frame, or null.
    const ChangeSet* marked = nullptr;
    FlowLayer flowLayer;
    MemberPanel memberPanel;
    bool dragging = false;
    // The press is the right button's: a drag pans, a release selects nothing.
    bool panHeld = false;
    // The press started on the minimap: the view follows the mouse until release.
    bool minimapHeld = false;
    ImVec2 dragStart;
    float dragCentreX = 0.0f;
    float dragCentreY = 0.0f;
    // The shapes of CanvasState::drawnEdges, index for index, and the edge under the mouse last frame (-1 for none): a click on it opens it.
    std::vector<EdgeShape> edgeShapes;
    int32_t mouseEdge = -1;
    // The selected symbol's references by far file and direction, as a click opens them; made again for another selection or model.
    const CodeModel* referencesModel = nullptr;
    NodeId referencesOf = 0;
    std::map<std::pair<NodeId, bool>, DrawnEdge> references;
};
