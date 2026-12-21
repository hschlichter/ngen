#include "windowbackendsdl.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <format>

namespace appshell {

auto WindowBackendSdl::start(SDL_Window* window) -> std::expected<void, std::string> {
    renderer = SDL_CreateRenderer(window, nullptr);
    if (renderer == nullptr) {
        return std::unexpected(std::format("SDL_CreateRenderer: {}", SDL_GetError()));
    }
    SDL_SetRenderVSync(renderer, 1);
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);
    return {};
}

auto WindowBackendSdl::beginFrame() -> void {
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
}

auto WindowBackendSdl::render() -> void {
    auto& io = ImGui::GetIO();
    SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColor(renderer, 20, 20, 24, 255);
    SDL_RenderClear(renderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
}

auto WindowBackendSdl::writeScreenshot(const std::string& path) -> std::expected<void, std::string> {
    auto* surface = SDL_RenderReadPixels(renderer, nullptr);
    if (surface == nullptr) {
        return std::unexpected(std::format("SDL_RenderReadPixels: {}", SDL_GetError()));
    }
    auto* rgba = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_ABGR8888);
    SDL_DestroySurface(surface);
    if (rgba == nullptr) {
        return std::unexpected(std::format("SDL_ConvertSurface: {}", SDL_GetError()));
    }
    bool written = stbi_write_png(path.c_str(), rgba->w, rgba->h, 4, rgba->pixels, rgba->pitch) != 0;
    SDL_DestroySurface(rgba);
    if (!written) {
        return std::unexpected(std::format("cannot write {}", path));
    }
    return {};
}

auto WindowBackendSdl::present() -> void {
    SDL_RenderPresent(renderer);
}

auto WindowBackendSdl::createTexture(uint32_t width, uint32_t height) -> ImTextureID {
    // ARGB8888 is B, G, R, A in memory on a little-endian machine; SDL draws it as the window's bytes, so sRGB stays sRGB.
    auto* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, (int) width, (int) height);
    if (texture == nullptr) {
        return ImTextureID_Invalid;
    }
    SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
    return (ImTextureID) (intptr_t) texture;
}

auto WindowBackendSdl::updateTexture(ImTextureID texture, const void* pixels, uint32_t pitch) -> bool {
    return SDL_UpdateTexture((SDL_Texture*) (intptr_t) texture, nullptr, pixels, (int) pitch);
}

auto WindowBackendSdl::destroyTexture(ImTextureID texture) -> void {
    if (texture != ImTextureID_Invalid) {
        SDL_DestroyTexture((SDL_Texture*) (intptr_t) texture);
    }
}

auto WindowBackendSdl::stop() -> void {
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    if (renderer != nullptr) {
        SDL_DestroyRenderer(renderer);
        renderer = nullptr;
    }
}

} // namespace appshell
