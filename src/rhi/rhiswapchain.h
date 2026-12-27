#pragma once

#include "rhitypes.h"

#include <expected>

class RhiSwapchain {
public:
    RhiSwapchain() = default;
    RhiSwapchain(const RhiSwapchain&) = delete;
    RhiSwapchain& operator=(const RhiSwapchain&) = delete;
    RhiSwapchain(RhiSwapchain&&) = default;
    RhiSwapchain& operator=(RhiSwapchain&&) = default;
    virtual ~RhiSwapchain() = default;

    virtual auto destroy() -> void = 0;
    virtual auto recreate(RhiExtent2D extent) -> std::expected<void, RhiError> = 0;
    virtual auto acquireNextImage(RhiSemaphore* signalSemaphore) -> std::expected<uint32_t, RhiError> = 0;
    virtual auto imageCount() -> uint32_t = 0;
    virtual auto extent() -> RhiExtent2D = 0;
    virtual auto image(uint32_t index) -> RhiTexture* = 0;
    virtual auto colorFormat() -> RhiFormat = 0;
    // Asks for presenting with or without vsync from the next recreate. Without, a frame is shown as soon as it is presented, and may tear;
    // a surface that can't present so keeps vsync. A swapchain starts with vsync.
    virtual auto setVsync(bool vsync) -> void = 0;
    // Whether the swapchain presents with vsync now. An offscreen swapchain presents to no display: false.
    virtual auto vsync() const -> bool = 0;
};

// A swapchain with no window (RhiDevice::createOffscreenSwapchain): images the device owns, which a program reads back after the frame (an
// editor's hosted view copies them into memory it shares with the editor). Acquire takes the images in turn and waits only for the image's
// last frame to finish; present only marks the image's frame finished. Its extent is the one asked for: resize makes the next acquire
// OutOfDate, and recreate takes the extent given.
class RhiOffscreenSwapchain : public RhiSwapchain {
public:
    // Any thread.
    virtual auto resize(RhiExtent2D extent) -> void = 0;
};
