#include "icons.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string>

namespace uiwidgets {

namespace {

// A point of the icon's unit square on screen.
struct Square {
    ImVec2 min;
    float size = 0.0f;

    auto at(float x, float y) const -> ImVec2 {
        return ImVec2(min.x + x * size, min.y + y * size);
    }
};

auto drawWindows(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // The window behind: only what the front one leaves showing, its top and right edges, and its title bar.
    std::array<ImVec2, 5> back = {square.at(0.30f, 0.38f), square.at(0.30f, 0.10f), square.at(0.92f, 0.10f), square.at(0.92f, 0.62f), square.at(0.70f, 0.62f)};
    drawList->AddPolyline(back.data(), (int) back.size(), colour, ImDrawFlags_None, thickness);
    drawList->AddRectFilled(square.at(0.30f, 0.10f), square.at(0.92f, 0.22f), colour);
    // The window in front, with its title bar.
    drawList->AddRect(square.at(0.08f, 0.38f), square.at(0.70f, 0.90f), colour, 0.0f, ImDrawFlags_None, thickness);
    drawList->AddRectFilled(square.at(0.08f, 0.38f), square.at(0.70f, 0.50f), colour);
}

auto drawOverlays(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // The top layer filled, the two under it as their front edges.
    drawList->AddQuadFilled(square.at(0.50f, 0.10f), square.at(0.92f, 0.31f), square.at(0.50f, 0.52f), square.at(0.08f, 0.31f), colour);
    std::array<ImVec2, 3> middle = {square.at(0.08f, 0.50f), square.at(0.50f, 0.71f), square.at(0.92f, 0.50f)};
    drawList->AddPolyline(middle.data(), (int) middle.size(), colour, ImDrawFlags_None, thickness);
    std::array<ImVec2, 3> bottom = {square.at(0.08f, 0.69f), square.at(0.50f, 0.90f), square.at(0.92f, 0.69f)};
    drawList->AddPolyline(bottom.data(), (int) bottom.size(), colour, ImDrawFlags_None, thickness);
}

auto drawViewMode(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A sphere lit from the right: its outline, its left half in shadow (filled).
    auto centre = square.at(0.5f, 0.5f);
    float radius = 0.40f * square.size;
    drawList->AddCircle(centre, radius, colour, 0, thickness);
    drawList->PathArcTo(centre, radius, std::numbers::pi_v<float> * 0.5f, std::numbers::pi_v<float> * 1.5f);
    drawList->PathFillConvex(colour);
}

// A filled arrowhead with its point at `tip`, pointing along `direction` (a unit vector), `length` long and as wide.
auto arrowhead(ImDrawList* drawList, ImVec2 tip, ImVec2 direction, float length, ImU32 colour) -> void {
    auto base = ImVec2(tip.x - direction.x * length, tip.y - direction.y * length);
    auto side = ImVec2(-direction.y * length * 0.5f, direction.x * length * 0.5f);
    drawList->AddTriangleFilled(tip, ImVec2(base.x + side.x, base.y + side.y), ImVec2(base.x - side.x, base.y - side.y), colour);
}

auto drawDisconnect(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // On the left the socket: a half-round cup open to the right; on the right the plug, pulled away: its body, two prongs towards the
    // socket and its cord out to the right edge.
    drawList->PathArcTo(square.at(0.30f, 0.5f), 0.20f * square.size, std::numbers::pi_v<float> * 0.5f, std::numbers::pi_v<float> * 1.5f);
    drawList->PathStroke(colour, ImDrawFlags_None, thickness);
    drawList->AddLine(square.at(0.06f, 0.5f), square.at(0.10f, 0.5f), colour, thickness);
    drawList->AddRectFilled(square.at(0.58f, 0.30f), square.at(0.76f, 0.70f), colour, 0.04f * square.size);
    drawList->AddLine(square.at(0.58f, 0.40f), square.at(0.46f, 0.40f), colour, thickness);
    drawList->AddLine(square.at(0.58f, 0.60f), square.at(0.46f, 0.60f), colour, thickness);
    drawList->AddLine(square.at(0.76f, 0.5f), square.at(0.94f, 0.5f), colour, thickness);
}

auto drawReconnect(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // Most of a circle, clockwise on screen from just right of the top, and an arrowhead where it ends.
    auto centre = square.at(0.5f, 0.52f);
    float radius = 0.33f * square.size;
    float start = -std::numbers::pi_v<float> * 0.5f + 0.6f;
    float end = start + 2.0f * std::numbers::pi_v<float> - 1.6f;
    drawList->PathArcTo(centre, radius, start, end);
    drawList->PathStroke(colour, ImDrawFlags_None, thickness);
    auto tip = ImVec2(centre.x + std::cos(end) * radius, centre.y + std::sin(end) * radius);
    // Along the circle where it ends, and away from its centre.
    auto along = ImVec2(-std::sin(end), std::cos(end));
    auto out = ImVec2(std::cos(end), std::sin(end));
    float head = 0.26f * square.size;
    auto point = ImVec2(tip.x + along.x * head, tip.y + along.y * head);
    auto outer = ImVec2(tip.x + out.x * head * 0.6f, tip.y + out.y * head * 0.6f);
    auto inner = ImVec2(tip.x - out.x * head * 0.6f, tip.y - out.y * head * 0.6f);
    drawList->AddTriangleFilled(point, outer, inner, colour);
}

auto drawSelect(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A mouse pointer leaning left: its head a triangle, its tail a bar down and to the right.
    drawList->AddTriangleFilled(square.at(0.22f, 0.04f), square.at(0.22f, 0.80f), square.at(0.78f, 0.60f), colour);
    drawList->AddQuadFilled(square.at(0.38f, 0.62f), square.at(0.54f, 0.56f), square.at(0.72f, 0.90f), square.at(0.56f, 0.96f), colour);
    (void) thickness;
}

auto drawMove(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A cross with an arrowhead at each end.
    float head = 0.24f * square.size;
    drawList->AddLine(square.at(0.5f, 0.18f), square.at(0.5f, 0.82f), colour, thickness);
    drawList->AddLine(square.at(0.18f, 0.5f), square.at(0.82f, 0.5f), colour, thickness);
    arrowhead(drawList, square.at(0.5f, 0.0f), ImVec2(0.0f, -1.0f), head, colour);
    arrowhead(drawList, square.at(0.5f, 1.0f), ImVec2(0.0f, 1.0f), head, colour);
    arrowhead(drawList, square.at(0.0f, 0.5f), ImVec2(-1.0f, 0.0f), head, colour);
    arrowhead(drawList, square.at(1.0f, 0.5f), ImVec2(1.0f, 0.0f), head, colour);
}

auto drawRotate(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // An axis upright through the middle, and an orbit round it seen from a little above, most of the way round, with an arrowhead where it
    // ends at the front.
    drawList->AddLine(square.at(0.5f, 0.02f), square.at(0.5f, 0.98f), colour, thickness);
    auto centre = square.at(0.5f, 0.55f);
    float radiusX = 0.46f * square.size;
    float radiusY = 0.22f * square.size;
    float pi = std::numbers::pi_v<float>;
    float start = pi * 0.75f;
    float end = start + pi * 1.55f;
    constexpr int segments = 24;
    for (int i = 0; i <= segments; i++) {
        float angle = start + (end - start) * (float) i / (float) segments;
        drawList->PathLineTo(ImVec2(centre.x + std::cos(angle) * radiusX, centre.y + std::sin(angle) * radiusY));
    }
    drawList->PathStroke(colour, ImDrawFlags_None, thickness);
    auto tip = ImVec2(centre.x + std::cos(end) * radiusX, centre.y + std::sin(end) * radiusY);
    auto along = ImVec2(-std::sin(end) * radiusX, std::cos(end) * radiusY);
    float length = std::sqrt(along.x * along.x + along.y * along.y);
    float head = 0.30f * square.size;
    auto direction = ImVec2(along.x / length, along.y / length);
    arrowhead(drawList, ImVec2(tip.x + direction.x * head * 0.6f, tip.y + direction.y * head * 0.6f), direction, head, colour);
}

auto drawScale(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // The large box's outline, the small box filled in its lower left corner, and an arrow from the small one's corner to the large one's.
    drawList->AddRect(square.at(0.06f, 0.06f), square.at(0.94f, 0.94f), colour, 0.0f, ImDrawFlags_None, thickness);
    drawList->AddRectFilled(square.at(0.06f, 0.56f), square.at(0.44f, 0.94f), colour);
    drawList->AddLine(square.at(0.44f, 0.56f), square.at(0.70f, 0.30f), colour, thickness);
    arrowhead(drawList, square.at(0.80f, 0.20f), ImVec2(0.7071f, -0.7071f), 0.26f * square.size, colour);
}

auto drawXform(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // Three axes from a corner: up, right, and towards the viewer down to the left.
    auto origin = square.at(0.36f, 0.64f);
    float head = 0.22f * square.size;
    drawList->AddLine(origin, square.at(0.36f, 0.20f), colour, thickness);
    arrowhead(drawList, square.at(0.36f, 0.04f), ImVec2(0.0f, -1.0f), head, colour);
    drawList->AddLine(origin, square.at(0.80f, 0.64f), colour, thickness);
    arrowhead(drawList, square.at(0.96f, 0.64f), ImVec2(1.0f, 0.0f), head, colour);
    drawList->AddLine(origin, square.at(0.08f, 0.92f), colour, thickness);
}

auto drawScope(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A folder: its tab filled, its body outlined.
    drawList->AddRectFilled(square.at(0.08f, 0.16f), square.at(0.44f, 0.30f), colour, 0.06f * square.size);
    drawList->AddRect(square.at(0.08f, 0.28f), square.at(0.92f, 0.86f), colour, 0.06f * square.size, ImDrawFlags_None, thickness);
}

auto drawPrim(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    drawList->AddQuad(square.at(0.5f, 0.10f), square.at(0.90f, 0.5f), square.at(0.5f, 0.90f), square.at(0.10f, 0.5f), colour, thickness);
}

auto drawMesh(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A cube seen from above a corner: its top face filled, its outline and the edges down from its near corner.
    auto top = square.at(0.5f, 0.06f);
    auto upperRight = square.at(0.90f, 0.27f);
    auto lowerRight = square.at(0.90f, 0.73f);
    auto bottom = square.at(0.5f, 0.94f);
    auto lowerLeft = square.at(0.10f, 0.73f);
    auto upperLeft = square.at(0.10f, 0.27f);
    auto near = square.at(0.5f, 0.48f);
    drawList->AddQuadFilled(top, upperRight, near, upperLeft, colour);
    std::array<ImVec2, 6> outline = {top, upperRight, lowerRight, bottom, lowerLeft, upperLeft};
    drawList->AddPolyline(outline.data(), (int) outline.size(), colour, ImDrawFlags_Closed, thickness);
    drawList->AddLine(near, bottom, colour, thickness);
}

auto drawSubset(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    drawList->AddRect(square.at(0.12f, 0.12f), square.at(0.88f, 0.88f), colour, 0.0f, ImDrawFlags_None, thickness);
    drawList->AddRectFilled(square.at(0.12f, 0.50f), square.at(0.50f, 0.88f), colour);
}

auto drawInstancer(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    (void) thickness;
    for (float y : {0.10f, 0.56f}) {
        for (float x : {0.10f, 0.56f}) {
            drawList->AddRectFilled(square.at(x, y), square.at(x + 0.34f, y + 0.34f), colour, 0.05f * square.size);
        }
    }
}

auto drawMaterial(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A sphere: its outline, its lower half filled, a highlight up and to the left.
    auto centre = square.at(0.5f, 0.5f);
    float radius = 0.42f * square.size;
    drawList->AddCircle(centre, radius, colour, 0, thickness);
    drawList->PathArcTo(centre, radius, 0.0f, std::numbers::pi_v<float>);
    drawList->PathFillConvex(colour);
    drawList->AddCircleFilled(square.at(0.36f, 0.32f), 0.09f * square.size, colour);
}

auto drawShader(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A node: a box, two inputs on its left and an output on its right.
    drawList->AddRect(square.at(0.26f, 0.18f), square.at(0.74f, 0.82f), colour, 0.08f * square.size, ImDrawFlags_None, thickness);
    float dot = 0.08f * square.size;
    drawList->AddLine(square.at(0.06f, 0.38f), square.at(0.26f, 0.38f), colour, thickness);
    drawList->AddLine(square.at(0.06f, 0.62f), square.at(0.26f, 0.62f), colour, thickness);
    drawList->AddLine(square.at(0.74f, 0.5f), square.at(0.94f, 0.5f), colour, thickness);
    drawList->AddCircleFilled(square.at(0.06f, 0.38f), dot, colour);
    drawList->AddCircleFilled(square.at(0.06f, 0.62f), dot, colour);
    drawList->AddCircleFilled(square.at(0.94f, 0.5f), dot, colour);
}

auto drawLight(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A sun: a disc and eight rays.
    auto centre = square.at(0.5f, 0.5f);
    drawList->AddCircleFilled(centre, 0.20f * square.size, colour);
    for (int i = 0; i < 8; i++) {
        float angle = (float) i * std::numbers::pi_v<float> * 0.25f;
        auto direction = ImVec2(std::cos(angle), std::sin(angle));
        auto from = ImVec2(centre.x + direction.x * 0.31f * square.size, centre.y + direction.y * 0.31f * square.size);
        auto to = ImVec2(centre.x + direction.x * 0.46f * square.size, centre.y + direction.y * 0.46f * square.size);
        drawList->AddLine(from, to, colour, thickness);
    }
}

auto drawCamera(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A film camera: two reels on top, the body, and the lens's cone to the right.
    drawList->AddCircle(square.at(0.22f, 0.24f), 0.13f * square.size, colour, 0, thickness);
    drawList->AddCircle(square.at(0.50f, 0.24f), 0.13f * square.size, colour, 0, thickness);
    drawList->AddRectFilled(square.at(0.06f, 0.42f), square.at(0.66f, 0.86f), colour, 0.05f * square.size);
    drawList->AddTriangleFilled(square.at(0.66f, 0.64f), square.at(0.96f, 0.44f), square.at(0.96f, 0.84f), colour);
}

auto drawLod(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    (void) thickness;
    drawList->AddRectFilled(square.at(0.08f, 0.08f), square.at(0.30f, 0.92f), colour);
    drawList->AddRectFilled(square.at(0.39f, 0.36f), square.at(0.61f, 0.92f), colour);
    drawList->AddRectFilled(square.at(0.70f, 0.62f), square.at(0.92f, 0.92f), colour);
}

// The curve of an eye's lid, from its left corner to its right: `height` above (negative) or below the middle at the centre.
auto eyelid(ImDrawList* drawList, const Square& square, float height) -> void {
    constexpr int segments = 12;
    for (int i = 0; i <= segments; i++) {
        float t = (float) i / (float) segments;
        drawList->PathLineTo(square.at(0.04f + 0.92f * t, 0.5f + height * std::sin(std::numbers::pi_v<float> * t)));
    }
}

auto drawEye(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    eyelid(drawList, square, -0.34f);
    drawList->PathStroke(colour, ImDrawFlags_None, thickness);
    eyelid(drawList, square, 0.34f);
    drawList->PathStroke(colour, ImDrawFlags_None, thickness);
    drawList->AddCircleFilled(square.at(0.5f, 0.5f), 0.17f * square.size, colour);
}

auto drawEyeClosed(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // The lower lid alone, and three lashes down from it.
    eyelid(drawList, square, 0.20f);
    drawList->PathStroke(colour, ImDrawFlags_None, thickness);
    drawList->AddLine(square.at(0.5f, 0.70f), square.at(0.5f, 0.90f), colour, thickness);
    drawList->AddLine(square.at(0.26f, 0.64f), square.at(0.16f, 0.82f), colour, thickness);
    drawList->AddLine(square.at(0.74f, 0.64f), square.at(0.84f, 0.82f), colour, thickness);
}

auto drawPayload(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // An open box, and an arrow down into it.
    std::array<ImVec2, 4> box = {square.at(0.10f, 0.46f), square.at(0.10f, 0.92f), square.at(0.90f, 0.92f), square.at(0.90f, 0.46f)};
    drawList->AddPolyline(box.data(), (int) box.size(), colour, ImDrawFlags_None, thickness);
    drawList->AddLine(square.at(0.5f, 0.04f), square.at(0.5f, 0.50f), colour, thickness);
    arrowhead(drawList, square.at(0.5f, 0.74f), ImVec2(0.0f, 1.0f), 0.30f * square.size, colour);
}

auto drawRevert(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // From the lower right, up over the top and down on the left, ending in an arrowhead pointing down.
    auto centre = square.at(0.54f, 0.56f);
    float radius = 0.34f * square.size;
    float pi = std::numbers::pi_v<float>;
    float start = pi * 0.30f;
    float end = -pi;
    drawList->PathArcTo(centre, radius, start, end);
    drawList->PathStroke(colour, ImDrawFlags_None, thickness);
    auto tip = ImVec2(centre.x + std::cos(end) * radius, centre.y + std::sin(end) * radius + 0.20f * square.size);
    arrowhead(drawList, tip, ImVec2(0.0f, 1.0f), 0.28f * square.size, colour);
}

// A sheet of paper with its top right corner folded, in the box from (left, top) to (right, bottom) of the unit square.
auto sheet(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness, float left, float top, float right, float bottom) -> void {
    float fold = (right - left) * 0.34f;
    std::array<ImVec2, 5> outline = {square.at(left, top), square.at(right - fold, top), square.at(right, top + fold), square.at(right, bottom), square.at(left, bottom)};
    drawList->AddPolyline(outline.data(), (int) outline.size(), colour, ImDrawFlags_Closed, thickness);
    std::array<ImVec2, 3> corner = {square.at(right - fold, top), square.at(right - fold, top + fold), square.at(right, top + fold)};
    drawList->AddPolyline(corner.data(), (int) corner.size(), colour, ImDrawFlags_None, thickness);
}

auto drawLayer(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // The sheet and two lines of text on it.
    sheet(drawList, square, colour, thickness, 0.16f, 0.06f, 0.84f, 0.94f);
    drawList->AddLine(square.at(0.30f, 0.52f), square.at(0.70f, 0.52f), colour, thickness);
    drawList->AddLine(square.at(0.30f, 0.72f), square.at(0.70f, 0.72f), colour, thickness);
}

auto drawEditsLayer(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A smaller sheet to the left, and a pencil across its lower right corner, its point down and to the left.
    sheet(drawList, square, colour, thickness, 0.08f, 0.06f, 0.66f, 0.84f);
    auto back = square.at(0.94f, 0.36f);
    auto front = square.at(0.56f, 0.74f);
    float half = 0.08f * square.size;
    // Across the pencil: a unit vector at right angles to it, scaled to half its width.
    float dx = front.x - back.x;
    float dy = front.y - back.y;
    float length = std::sqrt(dx * dx + dy * dy);
    auto across = ImVec2(-dy / length * half, dx / length * half);
    drawList->AddQuadFilled(ImVec2(back.x + across.x, back.y + across.y), ImVec2(front.x + across.x, front.y + across.y), ImVec2(front.x - across.x, front.y - across.y), ImVec2(back.x - across.x, back.y - across.y), colour);
    auto tip = square.at(0.46f, 0.84f);
    drawList->AddTriangleFilled(ImVec2(front.x + across.x, front.y + across.y), tip, ImVec2(front.x - across.x, front.y - across.y), colour);
}

auto drawSave(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A floppy disk: its outline, the shutter at the top and the label at the bottom.
    drawList->AddRect(square.at(0.10f, 0.10f), square.at(0.90f, 0.90f), colour, 0.10f * square.size, ImDrawFlags_None, thickness);
    drawList->AddRectFilled(square.at(0.30f, 0.10f), square.at(0.66f, 0.36f), colour);
    drawList->AddRect(square.at(0.26f, 0.56f), square.at(0.74f, 0.90f), colour, 0.0f, ImDrawFlags_None, thickness);
}

auto drawTarget(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    auto centre = square.at(0.5f, 0.5f);
    drawList->AddCircle(centre, 0.40f * square.size, colour, 0, thickness);
    drawList->AddCircleFilled(centre, 0.16f * square.size, colour);
}

auto drawStale(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // Two halves of a chain link with a gap between them, and a spark above and below the gap.
    float rounding = 0.14f * square.size;
    drawList->AddRect(square.at(0.06f, 0.36f), square.at(0.42f, 0.64f), colour, rounding, ImDrawFlags_None, thickness);
    drawList->AddRect(square.at(0.58f, 0.36f), square.at(0.94f, 0.64f), colour, rounding, ImDrawFlags_None, thickness);
    drawList->AddLine(square.at(0.44f, 0.10f), square.at(0.50f, 0.26f), colour, thickness);
    drawList->AddLine(square.at(0.56f, 0.90f), square.at(0.50f, 0.74f), colour, thickness);
}

auto drawFollow(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A shaft, its head, and the line it points at.
    drawList->AddLine(square.at(0.50f, 0.08f), square.at(0.50f, 0.62f), colour, thickness);
    drawList->AddTriangleFilled(square.at(0.24f, 0.48f), square.at(0.76f, 0.48f), square.at(0.50f, 0.76f), colour);
    drawList->AddLine(square.at(0.14f, 0.90f), square.at(0.86f, 0.90f), colour, thickness);
}

auto drawClear(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    auto centre = square.at(0.5f, 0.5f);
    float radius = 0.38f * square.size;
    drawList->AddCircle(centre, radius, colour, 0, thickness);
    float corner = radius * 0.7071f;
    drawList->AddLine(ImVec2(centre.x - corner, centre.y + corner), ImVec2(centre.x + corner, centre.y - corner), colour, thickness);
}

auto drawDetails(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    drawList->AddRect(square.at(0.10f, 0.14f), square.at(0.90f, 0.86f), colour, 0.08f * square.size, ImDrawFlags_None, thickness);
    drawList->AddRectFilled(square.at(0.10f, 0.58f), square.at(0.90f, 0.86f), colour, 0.08f * square.size, ImDrawFlags_RoundCornersBottom);
}

auto drawClose(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    drawList->AddLine(square.at(0.24f, 0.24f), square.at(0.76f, 0.76f), colour, thickness);
    drawList->AddLine(square.at(0.76f, 0.24f), square.at(0.24f, 0.76f), colour, thickness);
}

} // namespace

auto drawIcon(ImDrawList* drawList, ImVec2 min, float size, Icon icon, ImU32 colour) -> void {
    Square square{.min = min, .size = size};
    float thickness = std::max(1.0f, size * 0.09f);
    switch (icon) {
        case Icon::Windows:
            drawWindows(drawList, square, colour, thickness);
            break;
        case Icon::Overlays:
            drawOverlays(drawList, square, colour, thickness);
            break;
        case Icon::ViewMode:
            drawViewMode(drawList, square, colour, thickness);
            break;
        case Icon::Reconnect:
            drawReconnect(drawList, square, colour, thickness);
            break;
        case Icon::Disconnect:
            drawDisconnect(drawList, square, colour, thickness);
            break;
        case Icon::Select:
            drawSelect(drawList, square, colour, thickness);
            break;
        case Icon::Move:
            drawMove(drawList, square, colour, thickness);
            break;
        case Icon::Rotate:
            drawRotate(drawList, square, colour, thickness);
            break;
        case Icon::Scale:
            drawScale(drawList, square, colour, thickness);
            break;
        case Icon::Xform:
            drawXform(drawList, square, colour, thickness);
            break;
        case Icon::Scope:
            drawScope(drawList, square, colour, thickness);
            break;
        case Icon::Prim:
            drawPrim(drawList, square, colour, thickness);
            break;
        case Icon::Mesh:
            drawMesh(drawList, square, colour, thickness);
            break;
        case Icon::Subset:
            drawSubset(drawList, square, colour, thickness);
            break;
        case Icon::Instancer:
            drawInstancer(drawList, square, colour, thickness);
            break;
        case Icon::Material:
            drawMaterial(drawList, square, colour, thickness);
            break;
        case Icon::Shader:
            drawShader(drawList, square, colour, thickness);
            break;
        case Icon::Light:
            drawLight(drawList, square, colour, thickness);
            break;
        case Icon::Camera:
            drawCamera(drawList, square, colour, thickness);
            break;
        case Icon::Lod:
            drawLod(drawList, square, colour, thickness);
            break;
        case Icon::Eye:
            drawEye(drawList, square, colour, thickness);
            break;
        case Icon::EyeClosed:
            drawEyeClosed(drawList, square, colour, thickness);
            break;
        case Icon::Payload:
            drawPayload(drawList, square, colour, thickness);
            break;
        case Icon::Revert:
            drawRevert(drawList, square, colour, thickness);
            break;
        case Icon::Layer:
            drawLayer(drawList, square, colour, thickness);
            break;
        case Icon::EditsLayer:
            drawEditsLayer(drawList, square, colour, thickness);
            break;
        case Icon::Save:
            drawSave(drawList, square, colour, thickness);
            break;
        case Icon::Target:
            drawTarget(drawList, square, colour, thickness);
            break;
        case Icon::Stale:
            drawStale(drawList, square, colour, thickness);
            break;
        case Icon::Follow:
            drawFollow(drawList, square, colour, thickness);
            break;
        case Icon::Clear:
            drawClear(drawList, square, colour, thickness);
            break;
        case Icon::Details:
            drawDetails(drawList, square, colour, thickness);
            break;
        case Icon::Close:
            drawClose(drawList, square, colour, thickness);
            break;
    }
}

auto iconButton(const char* id, Icon icon, const char* tooltip, bool on) -> bool {
    float side = ImGui::GetFrameHeight();
    if (on) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    }
    auto label = std::string("##") + id;
    bool clicked = ImGui::Button(label.c_str(), ImVec2(side, side));
    if (on) {
        ImGui::PopStyleColor();
    }
    float padding = std::floor(side * 0.2f);
    auto min = ImGui::GetItemRectMin();
    drawIcon(ImGui::GetWindowDrawList(), ImVec2(min.x + padding, min.y + padding), side - 2.0f * padding, icon, ImGui::GetColorU32(ImGuiCol_Text));
    if (tooltip != nullptr && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tooltip);
    }
    return clicked;
}

auto icon(Icon icon, ImU32 colour, float size) -> void {
    float side = size > 0.0f ? size : ImGui::GetTextLineHeight();
    auto min = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(side, side));
    float padding = std::floor(side * 0.08f);
    drawIcon(ImGui::GetWindowDrawList(), ImVec2(min.x + padding, min.y + padding), side - 2.0f * padding, icon, colour);
}

auto smallIconButton(const char* id, Icon icon, ImU32 colour, const char* tooltip) -> bool {
    float side = ImGui::GetTextLineHeight();
    auto min = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, ImVec2(side, side));
    auto* drawList = ImGui::GetWindowDrawList();
    if (ImGui::IsItemHovered()) {
        drawList->AddRectFilled(min, ImVec2(min.x + side, min.y + side), ImGui::GetColorU32(ImGuiCol_FrameBgHovered), 0.15f * side);
        if (tooltip != nullptr) {
            ImGui::SetTooltip("%s", tooltip);
        }
    }
    float padding = std::floor(side * 0.12f);
    drawIcon(drawList, ImVec2(min.x + padding, min.y + padding), side - 2.0f * padding, icon, colour);
    return clicked;
}

} // namespace uiwidgets
