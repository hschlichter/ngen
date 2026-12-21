#pragma once

#include <imgui.h>

#include <cstdint>
#include <expected>
#include <string>

struct SDL_Window;

namespace appshell {

// Draws Dear ImGui into the shell's window. The shell owns the window, the ImGui context and the frame loop; a backend owns the GPU side:
// what ImGui's draw data is rendered with, and how a frame's pixels are read back for a screenshot. SDL's renderer is the one backend today
// (WindowBackendSdl); a tool that draws 3D gets another on the RHI.
class WindowBackend {
public:
    virtual ~WindowBackend() = default;
    // Creates the GPU side for the window and starts ImGui's platform and renderer backends; the ImGui context exists.
    virtual auto start(SDL_Window* window) -> std::expected<void, std::string> = 0;
    // Before ImGui::NewFrame.
    virtual auto beginFrame() -> void = 0;
    // After ImGui::Render: renders the frame's draw data. The frame is not shown until present().
    virtual auto render() -> void = 0;
    // Writes the rendered frame as an RGBA PNG; between render() and present().
    virtual auto writeScreenshot(const std::string& path) -> std::expected<void, std::string> = 0;
    virtual auto present() -> void = 0;
    // Stops ImGui's backends and frees the GPU side, before the ImGui context goes.
    virtual auto stop() -> void = 0;

    // A texture a tool fills from the CPU and draws with ImGui::Image (the editor's 3D View shows a view's frames in one). Its pixels are BGRA,
    // 8 bits a channel, sRGB-encoded as the window shows them, rows `pitch` bytes apart. Null when it can't be made.
    virtual auto createTexture(uint32_t width, uint32_t height) -> ImTextureID = 0;
    virtual auto updateTexture(ImTextureID texture, const void* pixels, uint32_t pitch) -> bool = 0;
    virtual auto destroyTexture(ImTextureID texture) -> void = 0;
};

} // namespace appshell
