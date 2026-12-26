#include "rhiswapchainoffscreenvulkan.h"

#include "rhidevicevulkan.h"
#include "rhiresourcesvulkan.h"

#include <vulkan/vk_enum_string_helper.h>

#include <format>

namespace {

auto packExtent(RhiExtent2D extent) -> uint64_t {
    return (uint64_t) extent.width | ((uint64_t) extent.height << 32);
}

} // namespace

auto RhiSwapchainOffscreenVulkan::init(RhiExtent2D extent) -> bool {
    wanted.store(packExtent(extent), std::memory_order_relaxed);
    return createImages(extent);
}

auto RhiSwapchainOffscreenVulkan::createImages(RhiExtent2D extent) -> bool {
    next = 0;
    for (uint32_t i = 0; i < count; i++) {
        auto name = std::format("offscreenimage{}", i);
        Image created;
        created.texture = owner.createTexture({
            .width = extent.width,
            .height = extent.height,
            .format = format,
            .usage = RhiTextureUsage::ColorAttachment | RhiTextureUsage::TransferSrc | RhiTextureUsage::TransferDst | RhiTextureUsage::Sampled,
            .debugName = name.c_str(),
        });
        if (created.texture == nullptr) {
            destroyImages();
            return false;
        }
        VkFenceCreateInfo fenceInfo = {
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        };
        auto result = vkCreateFence(device, &fenceInfo, nullptr, &created.finished);
        if (result != VK_SUCCESS) {
            owner.destroyTexture(created.texture);
            owner.report(RhiMessageSeverity::Error, std::format("vkCreateFence failed: {}({})", string_VkResult(result), (int) result));
            destroyImages();
            return false;
        }
        images.push_back(created);
    }
    // The extent is the images': it changes only once they are all made.
    ext = extent;
    owner.report(RhiMessageSeverity::Info, std::format("offscreen swapchain extent: {}x{}, {} images", extent.width, extent.height, count));
    return true;
}

auto RhiSwapchainOffscreenVulkan::destroyImages() -> void {
    std::vector<VkFence> fences;
    for (const auto& image : images) {
        if (image.submitted) {
            fences.push_back(image.finished);
        }
    }
    if (!fences.empty()) {
        vkWaitForFences(device, (uint32_t) fences.size(), fences.data(), VK_TRUE, UINT64_MAX);
    }
    for (auto& image : images) {
        if (image.texture != nullptr) {
            owner.destroyTexture(image.texture);
        }
        if (image.finished != VK_NULL_HANDLE) {
            vkDestroyFence(device, image.finished, nullptr);
        }
    }
    images.clear();
}

auto RhiSwapchainOffscreenVulkan::destroy() -> void {
    destroyImages();
}

auto RhiSwapchainOffscreenVulkan::recreate(RhiExtent2D extent) -> std::expected<void, RhiError> {
    destroyImages();
    if (!createImages(extent)) {
        return std::unexpected(RhiError::Failed);
    }
    return {};
}

auto RhiSwapchainOffscreenVulkan::resize(RhiExtent2D extent) -> void {
    wanted.store(packExtent(extent), std::memory_order_relaxed);
}

auto RhiSwapchainOffscreenVulkan::acquireNextImage(RhiSemaphore* signalSemaphore) -> std::expected<uint32_t, RhiError> {
    // A recreate that failed left no images: out of date, so the next frame tries again.
    if (images.empty()) {
        return std::unexpected(RhiError::OutOfDate);
    }
    if (wanted.load(std::memory_order_relaxed) != packExtent(ext)) {
        return std::unexpected(RhiError::OutOfDate);
    }
    auto index = next;
    next = (next + 1) % (uint32_t) images.size();
    auto& image = images[index];
    if (image.submitted) {
        vkWaitForFences(device, 1, &image.finished, VK_TRUE, UINT64_MAX);
        vkResetFences(device, 1, &image.finished);
        image.submitted = false;
    }
    // Nothing to wait for besides the fence: the semaphore the frame waits on is signalled at once.
    auto* semaphore = static_cast<RhiSemaphoreVulkan*>(signalSemaphore);
    VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .signalSemaphoreCount = semaphore != nullptr ? 1u : 0u,
        .pSignalSemaphores = semaphore != nullptr ? &semaphore->semaphore : nullptr,
    };
    auto result = vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE);
    if (result != VK_SUCCESS) {
        owner.report(RhiMessageSeverity::Error, std::format("vkQueueSubmit (offscreen acquire) failed: {}({})", string_VkResult(result), (int) result));
        return std::unexpected(RhiError::Failed);
    }
    return index;
}

auto RhiSwapchainOffscreenVulkan::present(RhiSemaphore* waitSemaphore, uint32_t index) -> std::expected<void, RhiError> {
    // The frame's semaphore is waited for here, as a window's present waits for it, and the image's fence marks the frame done.
    auto* semaphore = static_cast<RhiSemaphoreVulkan*>(waitSemaphore);
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = semaphore != nullptr ? 1u : 0u,
        .pWaitSemaphores = semaphore != nullptr ? &semaphore->semaphore : nullptr,
        .pWaitDstStageMask = semaphore != nullptr ? &waitStage : nullptr,
    };
    auto result = vkQueueSubmit(queue, 1, &submit, images[index].finished);
    if (result != VK_SUCCESS) {
        owner.report(RhiMessageSeverity::Error, std::format("vkQueueSubmit (offscreen present) failed: {}({})", string_VkResult(result), (int) result));
        return std::unexpected(RhiError::Failed);
    }
    images[index].submitted = true;
    return {};
}
