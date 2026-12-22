#include "camera.h"

#include "projection.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

// Pick a stable horizontal axis perpendicular to worldUp for yaw=0.
static auto horizontalReference(glm::vec3 worldUp) -> glm::vec3 {
    // When worldUp ≈ ±X, fall back to Y; otherwise use X.
    return std::abs(worldUp.x) > 0.9f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
}

auto Camera::forward() const -> glm::vec3 {
    auto yawRad = glm::radians(yaw);
    auto pitchRad = glm::radians(pitch);
    auto axisA = horizontalReference(worldUp);
    // axisA × worldUp (not worldUp × axisA) so yaw increases clockwise viewed from +worldUp,
    // matching the original Y-up behavior (yaw=90° → +Z).
    auto axisB = glm::normalize(glm::cross(axisA, worldUp));
    return glm::normalize(axisA * (std::cos(pitchRad) * std::cos(yawRad)) + axisB * (std::cos(pitchRad) * std::sin(yawRad)) + worldUp * std::sin(pitchRad));
}

auto Camera::right() const -> glm::vec3 {
    return glm::normalize(glm::cross(forward(), worldUp));
}

auto Camera::handleMouseMotion(float xrel, float yrel) -> void {
    yaw += xrel * mouseSensitivity;
    pitch -= yrel * mouseSensitivity;
    pitch = std::min(pitch, 89.0f);
    pitch = std::max(pitch, -89.0f);
}

auto Camera::update(const CameraMove& move, float dt) -> void {
    auto fwd = forward();
    auto r = right();
    auto up = worldUp;
    // Following the ground: forward is the heading across it (right is level already), and the up axis changes the height above it.
    if (followHeight) {
        fwd = glm::cross(worldUp, r);
        up = glm::vec3(0.0f);
    }
    auto spd = move.fast ? speed * 5.0f : speed;
    position += fwd * spd * dt * move.forward;
    position += r * spd * dt * move.right;
    position += up * spd * dt * move.up;
    if (followHeight) {
        *followHeight = std::max(0.0f, *followHeight + (spd * dt * move.up));
    }
}

auto Camera::orbit(glm::vec3 pivot, float yawDegrees, float pitchDegrees) -> void {
    auto newPitch = std::clamp(pitch + pitchDegrees, -89.0f, 89.0f);
    // Pitching turns forward toward worldUp around right; yaw grows clockwise seen from +worldUp (forward()), so it turns the other way
    // round worldUp. The camera and its offset from the pivot turn together.
    auto pitchTurn = glm::rotate(glm::mat4(1.0f), glm::radians(newPitch - pitch), right());
    auto yawTurn = glm::rotate(glm::mat4(1.0f), glm::radians(-yawDegrees), worldUp);
    auto offset = glm::vec3(yawTurn * pitchTurn * glm::vec4(position - pivot, 0.0f));
    position = pivot + offset;
    yaw += yawDegrees;
    pitch = newPitch;
}

auto Camera::dolly(glm::vec3 pivot, float steps) -> void {
    auto offset = position - pivot;
    auto distance = glm::length(offset);
    if (distance < 1e-6f) {
        return;
    }
    auto next = std::max(distance * std::pow(0.85f, steps), projectionNear);
    position = pivot + (offset * (next / distance));
}

auto Camera::snapToAxis(int axis, bool negative) -> void {
    switch (axis) {
        case 0:
            yaw = negative ? 180.0f : 0.0f;
            pitch = 0.0f;
            break;
        case 1:
            pitch = negative ? -89.0f : 89.0f;
            break;
        case 2:
            yaw = negative ? -90.0f : 90.0f;
            pitch = 0.0f;
            break;
    }
}

auto Camera::viewMatrix() const -> glm::mat4 {
    auto fwd = forward();
    return glm::lookAt(position, position + fwd, worldUp);
}

auto Camera::place(const glm::mat4& cameraTransform) -> void {
    position = glm::vec3(cameraTransform[3]);
    lookAlong(-glm::vec3(cameraTransform[2]));
}

auto Camera::lookAlong(glm::vec3 look) -> void {
    if (glm::dot(look, look) < 1e-12f) {
        return;
    }
    look = glm::normalize(look);
    // The inverse of forward(): pitch from the up component, yaw from the two horizontal ones.
    auto axisA = horizontalReference(worldUp);
    auto axisB = glm::normalize(glm::cross(axisA, worldUp));
    auto up = std::clamp(glm::dot(look, worldUp), -1.0f, 1.0f);
    pitch = std::clamp(glm::degrees(std::asin(up)), -89.0f, 89.0f);
    yaw = glm::degrees(std::atan2(glm::dot(look, axisB), glm::dot(look, axisA)));
}

auto Camera::frame(const AABB& bounds, float fovRadians) -> void {
    if (!bounds.valid()) {
        return;
    }
    auto center = (bounds.min + bounds.max) * 0.5f;
    auto radius = glm::length(bounds.max - bounds.min) * 0.5f;
    // Distance such that the bounding sphere fits in the vertical FOV, with a
    // small padding so the object isn't right against the screen edge.
    auto dist = std::max(radius / std::sin(fovRadians * 0.5f), 0.01f) * 1.2f;
    position = center - forward() * dist;
}

auto Camera::scaleSpeed(float steps) -> void {
    speed = std::clamp(speed * std::pow(1.25f, steps), 0.1f, 5000.0f);
}

auto CameraBookmarks::setPath(std::string path) -> void {
    file = std::move(path);
    bookmarks.clear();
    if (file.empty()) {
        return;
    }
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        CameraBookmark bookmark;
        if (fields >> bookmark.name >> bookmark.pose[0] >> bookmark.pose[1] >> bookmark.pose[2] >> bookmark.pose[3] >> bookmark.pose[4]) {
            bookmarks.push_back(bookmark);
        }
    }
}

auto CameraBookmarks::add(const std::string& name, const Camera& camera) -> CameraBookmark {
    CameraBookmark bookmark;
    bookmark.name = name;
    for (auto& c : bookmark.name) {
        if (c == ' ') {
            c = '_';
        }
    }
    bookmark.pose[0] = camera.position.x;
    bookmark.pose[1] = camera.position.y;
    bookmark.pose[2] = camera.position.z;
    bookmark.pose[3] = camera.yaw;
    bookmark.pose[4] = camera.pitch;
    auto same = std::ranges::find_if(bookmarks, [&](const CameraBookmark& other) { return other.name == bookmark.name; });
    if (same != bookmarks.end()) {
        *same = bookmark;
    } else {
        bookmarks.push_back(bookmark);
    }
    save();
    return bookmark;
}

auto CameraBookmarks::remove(const std::string& name) -> bool {
    auto removed = std::erase_if(bookmarks, [&](const CameraBookmark& bookmark) { return bookmark.name == name; });
    if (removed == 0) {
        return false;
    }
    save();
    return true;
}

auto CameraBookmarks::find(const std::string& name) const -> const CameraBookmark* {
    auto found = std::ranges::find_if(bookmarks, [&](const CameraBookmark& bookmark) { return bookmark.name == name; });
    if (found == bookmarks.end()) {
        return nullptr;
    }
    return &*found;
}

auto CameraBookmarks::apply(Camera& camera, const CameraBookmark& bookmark) -> void {
    camera.position = glm::vec3(bookmark.pose[0], bookmark.pose[1], bookmark.pose[2]);
    camera.yaw = bookmark.pose[3];
    camera.pitch = bookmark.pose[4];
}

auto CameraBookmarks::save() const -> void {
    if (file.empty()) {
        return;
    }
    std::ofstream out(file);
    for (const auto& bookmark : bookmarks) {
        out << bookmark.name << ' ' << bookmark.pose[0] << ' ' << bookmark.pose[1] << ' ' << bookmark.pose[2] << ' ' << bookmark.pose[3] << ' ' << bookmark.pose[4] << '\n';
    }
}
