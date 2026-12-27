#pragma once

#include "rhiswapchain.h"

#include <atomic>
#include <expected>
#include <vector>
#include <vulkan/vulkan.h>

class RhiDeviceVulkan;

// RhiOffscreenSwapchain on Vulkan. Each image has a fence that present signals once the frame's work is done; acquire waits for it before it
// hands the image out again, and signals the acquire semaphore with an empty submit, as a window's acquire signals it when the display lets
// go of the image. A fence is waited for only when a present was submitted with it, so a submit that failed never leaves a wait that can't
// end.
class RhiSwapchainOffscreenVulkan final : public RhiOffscreenSwapchain {
public:
    RhiSwapchainOffscreenVulkan(RhiDeviceVulkan& owner, VkDevice device, VkQueue queue) : owner(owner), device(device), queue(queue) {}

    auto init(RhiExtent2D extent) -> bool;
    auto destroy() -> void override;
    auto recreate(RhiExtent2D extent) -> std::expected<void, RhiError> override;
    auto acquireNextImage(RhiSemaphore* signalSemaphore) -> std::expected<uint32_t, RhiError> override;
    auto imageCount() -> uint32_t override { return (uint32_t) images.size(); }
    auto extent() -> RhiExtent2D override { return ext; }
    auto image(uint32_t index) -> RhiTexture* override { return images[index].texture; }
    auto colorFormat() -> RhiFormat override { return format; }
    auto resize(RhiExtent2D extent) -> void override;
    // No display to wait for: a program paces its reads itself.
    auto setVsync(bool) -> void override {}
    auto vsync() const -> bool override { return false; }

    // RhiDevice::present for this swapchain.
    auto present(RhiSemaphore* waitSemaphore, uint32_t index) -> std::expected<void, RhiError>;

    // As many as a window's swapchain usually has, so the renderer keeps as many frames in flight.
    static constexpr uint32_t count = 3;
    static constexpr RhiFormat format = RhiFormat::B8G8R8A8_SRGB;

private:
    struct Image {
        RhiTexture* texture = nullptr;
        VkFence finished = VK_NULL_HANDLE; // present signals it once the image's frame is done
        bool submitted = false;            // a present was submitted with `finished`, and no acquire has waited for it yet
    };

    auto createImages(RhiExtent2D extent) -> bool;
    auto destroyImages() -> void;

    RhiDeviceVulkan& owner;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::vector<Image> images;
    RhiExtent2D ext = {};
    uint32_t next = 0;
    // The extent resize asked for, the width in the low 32 bits and the height in the high: one value, so acquire never sees half a resize.
    std::atomic<uint64_t> wanted = 0;
};
