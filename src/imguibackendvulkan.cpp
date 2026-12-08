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

    ImGui_ImplSDL3_InitForVulkan(window);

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
    ImGui_ImplSDL3_ProcessEvent(event);
    auto& io = ImGui::GetIO();
    return io.WantCaptureMouse || io.WantCaptureKeyboard;
}

auto ImGuiBackendVulkan::beginFrame() -> void {
    frameLock = std::unique_lock(textureMutex);
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame();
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
    ImGui_ImplSDL3_Shutdown();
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
