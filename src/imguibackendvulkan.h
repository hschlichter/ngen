#pragma once

#include "imguibackend.h"

#include <vulkan/vulkan.h>

#include <chrono>
#include <cstdint>
#include <mutex>

union SDL_Event;
struct SDL_Window;

// ImGui on top of the Vulkan backend via imgui_impl_vulkan and imgui_impl_sdl3.
// Application-level: knows SDL and Vulkan, sits next to main.cpp.
//
// With no window (a headless view), imgui_impl_sdl3 isn't used: the events (a hosted view's, which the editor's 3D View pane sent in the
// frame's pixels) go to ImGui here, and the display is the frame's size (setDisplaySize).
class ImGuiBackendVulkan : public ImGuiBackend {
public:
    explicit ImGuiBackendVulkan(SDL_Window* window) : window(window) {}

    // Without a window: the size ImGui lays out in, in pixels, set before each frame.
    auto setDisplaySize(uint32_t width, uint32_t height) -> void {
        displayWidth = width;
        displayHeight = height;
    }

    auto init(const ImGuiBackendInitInfo& info) -> void override;
    auto processEvent(const SDL_Event* event) -> bool;
    auto beginFrame() -> void override;
    auto endFrame() -> ImGuiFrameSnapshot override;
    auto renderDrawData(RhiCommandBuffer* cmd, ImGuiFrameSnapshot& snapshot) -> void override;
    auto shutdown() -> void override;
    auto registerTexture(RhiTexture* texture, RhiSampler* sampler) -> uint64_t override;
    auto unregisterTexture(uint64_t id) -> void override;

private:
    SDL_Window* window = nullptr;
    uint32_t displayWidth = 1;
    uint32_t displayHeight = 1;
    std::chrono::steady_clock::time_point lastFrame;
    VkDevice vkDevice = VK_NULL_HANDLE;
    VkDescriptorPool imguiPool = VK_NULL_HANDLE;
    bool srgbTarget = false; // imgui's sRGB colours are linearised for an sRGB target
    // ImGui's textures (the font atlas) are built on the main thread and uploaded on the render thread. The main thread holds the lock from
    // beginFrame to endFrame, while ImGui may add glyphs; the render thread takes it to upload a frame's texture changes, only for a frame
    // that had some. Without it, glyphs added during an upload were marked uploaded with it and never drawn.
    std::mutex textureMutex;
    std::unique_lock<std::mutex> frameLock;
};
