#pragma once

#include "windowbackend.h"

struct SDL_Renderer;

namespace appshell {

// SDL's 2D renderer, with vsync, and ImGui's SDL3 platform and SDL renderer backends. Offscreen (SDL_VIDEODRIVER=offscreen) it renders in
// software, so a scripted run needs no GPU.
class WindowBackendSdl final : public WindowBackend {
public:
    auto start(SDL_Window* window) -> std::expected<void, std::string> override;
    auto beginFrame() -> void override;
    auto render() -> void override;
    auto writeScreenshot(const std::string& path) -> std::expected<void, std::string> override;
    auto present() -> void override;
    auto stop() -> void override;
    auto createTexture(uint32_t width, uint32_t height) -> ImTextureID override;
    auto updateTexture(ImTextureID texture, const void* pixels, uint32_t pitch) -> bool override;
    auto destroyTexture(ImTextureID texture) -> void override;

private:
    SDL_Renderer* renderer = nullptr;
};

} // namespace appshell
