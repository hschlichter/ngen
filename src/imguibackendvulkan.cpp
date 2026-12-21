#include "imguibackendvulkan.h"
#include "log.h"
#include "profile.h"
#include "rhicommandbuffervulkan.h"
#include "rhidevicevulkan.h"
#include "rhiresourcesvulkan.h"
#include "uistyle.h"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>

#include <SDL3/SDL.h>

#include <algorithm>

// imgui_impl_sdl3's key mapping, which it doesn't declare in its header.
ImGuiKey ImGui_ImplSDL3_KeyEventToImGuiKey(SDL_Keycode keycode, SDL_Scancode scancode);

namespace {

// SDL's mouse buttons as ImGui numbers them: left, right, middle, then the extra ones.
auto imguiMouseButton(uint8_t button) -> int {
    switch (button) {
        case SDL_BUTTON_LEFT:
            return 0;
        case SDL_BUTTON_RIGHT:
            return 1;
        case SDL_BUTTON_MIDDLE:
            return 2;
        case SDL_BUTTON_X1:
            return 3;
        case SDL_BUTTON_X2:
            return 4;
        default:
            return -1;
    }
}

// An event with no window (a headless view; a hosted view's are the editor's), as imgui_impl_sdl3 would give it to ImGui from a window.
auto processHostedEvent(const SDL_Event& event) -> void {
    auto& io = ImGui::GetIO();
    switch (event.type) {
        case SDL_EVENT_MOUSE_MOTION:
            io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
            io.AddMousePosEvent(event.motion.x, event.motion.y);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            auto button = imguiMouseButton(event.button.button);
            if (button < 0) {
                break;
            }
            io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
            io.AddMousePosEvent(event.button.x, event.button.y);
            io.AddMouseButtonEvent(button, event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
            break;
        }
        case SDL_EVENT_MOUSE_WHEEL:
            io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
            io.AddMouseWheelEvent(-event.wheel.x, event.wheel.y);
            break;
        case SDL_EVENT_TEXT_INPUT:
            io.AddInputCharactersUTF8(event.text.text);
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {
            bool down = event.type == SDL_EVENT_KEY_DOWN;
            io.AddKeyEvent(ImGuiMod_Ctrl, (event.key.mod & SDL_KMOD_CTRL) != 0);
            io.AddKeyEvent(ImGuiMod_Shift, (event.key.mod & SDL_KMOD_SHIFT) != 0);
            io.AddKeyEvent(ImGuiMod_Alt, (event.key.mod & SDL_KMOD_ALT) != 0);
            io.AddKeyEvent(ImGuiMod_Super, (event.key.mod & SDL_KMOD_GUI) != 0);
            auto key = ImGui_ImplSDL3_KeyEventToImGuiKey(event.key.key, event.key.scancode);
            io.AddKeyEvent(key, down);
            io.SetKeyEventNativeData(key, (int) event.key.key, (int) event.key.scancode, (int) event.key.scancode);
            break;
        }
        default:
            break;
    }
}

} // namespace

auto ImGuiBackendVulkan::init(const ImGuiBackendInitInfo& info) -> void {
    auto* vkDev = static_cast<RhiDeviceVulkan*>(info.device);
    vkDevice = vkDev->vkDevice();

    // Dedicated descriptor pool for ImGui
    VkDescriptorPoolSize poolSizes[] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 100},
    };
    VkDescriptorPoolCreateInfo poolInfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
        .maxSets = 100,
        .poolSizeCount = 1,
        .pPoolSizes = poolSizes,
    };
    vkCreateDescriptorPool(vkDevice, &poolInfo, nullptr, &imguiPool);

    ImGui::CreateContext();
    uistyle::apply();

    if (window != nullptr) {
        ImGui_ImplSDL3_InitForVulkan(window);
    } else {
        ImGui::GetIO().BackendPlatformName = "ngen-view, no window";
    }

    auto colorFormat = RhiDeviceVulkan::toVkFormat(info.colorFormat);
    srgbTarget = info.colorFormat == RhiFormat::B8G8R8A8_SRGB || info.colorFormat == RhiFormat::R8G8B8A8_SRGB;

    VkPipelineRenderingCreateInfo renderingInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &colorFormat,
    };

    ImGui_ImplVulkan_InitInfo initInfo = {};
    initInfo.ApiVersion = VK_API_VERSION_1_3;
    initInfo.Instance = vkDev->vkInstance();
    initInfo.PhysicalDevice = vkDev->vkPhysicalDevice();
    initInfo.Device = vkDevice;
    initInfo.QueueFamily = vkDev->vkQueueFamilyIndex();
    initInfo.Queue = vkDev->vkGraphicsQueue();
    initInfo.DescriptorPool = imguiPool;
    initInfo.MinImageCount = info.imageCount;
    initInfo.ImageCount = info.imageCount;
    initInfo.UseDynamicRendering = true;
    initInfo.PipelineInfoMain.PipelineRenderingCreateInfo = renderingInfo;

    ImGui_ImplVulkan_Init(&initInfo);

    LOG_EVENT("Engine", "ImGuiInitialized", "imgui").text("Dear ImGui initialized");
}

auto ImGuiBackendVulkan::processEvent(const SDL_Event* event) -> bool {
    if (window != nullptr) {
        ImGui_ImplSDL3_ProcessEvent(event);
    } else {
        processHostedEvent(*event);
    }
    auto& io = ImGui::GetIO();
    return io.WantCaptureMouse || io.WantCaptureKeyboard;
}

auto ImGuiBackendVulkan::beginFrame() -> void {
    frameLock = std::unique_lock(textureMutex);
    ImGui_ImplVulkan_NewFrame();
    if (window != nullptr) {
        ImGui_ImplSDL3_NewFrame();
    } else {
        auto& io = ImGui::GetIO();
        io.DisplaySize = ImVec2((float) displayWidth, (float) displayHeight);
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        auto now = std::chrono::steady_clock::now();
        float delta = 1.0f / 60.0f;
        if (lastFrame != std::chrono::steady_clock::time_point{}) {
            delta = std::max(std::chrono::duration<float>(now - lastFrame).count(), 1.0e-4f);
        }
        io.DeltaTime = delta;
        lastFrame = now;
    }
    ImGui::NewFrame();
}

auto ImGuiBackendVulkan::endFrame() -> ImGuiFrameSnapshot {
    ImGui::Render();
    ImGuiFrameSnapshot snapshot;
    snapshot.cloneFrom(ImGui::GetDrawData(), srgbTarget);
    frameLock.unlock();
    return snapshot;
}

auto ImGuiBackendVulkan::renderDrawData(RhiCommandBuffer* cmd, ImGuiFrameSnapshot& snapshot) -> void {
    if (!snapshot.valid) {
        return;
    }
    if (snapshot.texturesChanged && snapshot.textures != nullptr) {
        PROFILE_ZONE("ImGuiTextureUpload", Ui);
        std::lock_guard lock(textureMutex);
        for (auto* tex : *snapshot.textures) {
            if (tex->Status != ImTextureStatus_OK) {
                ImGui_ImplVulkan_UpdateTexture(tex);
            }
        }
    }
    ImDrawData drawData;
    snapshot.fillDrawData(drawData);
    auto* vkCmd = static_cast<RhiCommandBufferVulkan*>(cmd);
    ImGui_ImplVulkan_RenderDrawData(&drawData, vkCmd->cmd);
}

auto ImGuiBackendVulkan::shutdown() -> void {
    ImGui_ImplVulkan_Shutdown();
    if (window != nullptr) {
        ImGui_ImplSDL3_Shutdown();
    }
    ImGui::DestroyContext();

    if (imguiPool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(vkDevice, imguiPool, nullptr);
        imguiPool = VK_NULL_HANDLE;
    }
}

auto ImGuiBackendVulkan::registerTexture(RhiTexture* texture, RhiSampler* sampler) -> uint64_t {
    auto* vkTex = static_cast<RhiTextureVulkan*>(texture);
    auto* vkSampler = static_cast<RhiSamplerVulkan*>(sampler);
    auto set = ImGui_ImplVulkan_AddTexture(vkSampler->sampler, vkTex->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return (uint64_t) set;
}

auto ImGuiBackendVulkan::unregisterTexture(uint64_t id) -> void {
    if (id == 0) {
        return;
    }
    ImGui_ImplVulkan_RemoveTexture((VkDescriptorSet) id);
}
