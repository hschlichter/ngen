#include "directlights.h"

#include "deletionqueue.h"
#include "framegraph.h"
#include "framelights.h"
#include "rhidevice.h"

#include <algorithm>
#include <cmath>

auto gpuDirectLight(const RenderLight& light) -> GpuDirectLight {
    if (light.type == LightType::Point) {
        return {
            .directionOrPosition = glm::vec4(glm::vec3(light.worldTransform[3]), 1.0f),
            .strengthAndSize = glm::vec4(lightStrength(light), std::max(light.radius, minPointDistance)),
        };
    }
    return {
        .directionOrPosition = glm::vec4(lightDirection(light), 0.0f),
        .strengthAndSize = glm::vec4(lightStrength(light), std::sin(glm::radians(std::clamp(light.angle, 0.0f, 180.0f) * 0.5f))),
    };
}

auto DirectLights::init(RhiDevice* rhiDevice, uint32_t frameContexts, DeletionQueue* queue) -> bool {
    device = rhiDevice;
    deletionQueue = queue;
    slots.assign(frameContexts, {});
    ensureCapacity(0, 0);
    return capacity > 0;
}

auto DirectLights::destroy() -> void {
    growth.discard(device);
    for (auto& slot : slots) {
        if (slot.buffer != nullptr) {
            device->destroyBuffer(slot.buffer);
        }
        slot = {};
    }
}

auto DirectLights::ensureCapacity(uint32_t needed, uint64_t frame) -> void {
    auto grownCapacity = [](uint64_t wanted) -> uint64_t {
        constexpr uint64_t minCapacity = 64;
        return std::min<uint64_t>(std::max(wanted, minCapacity), UINT32_MAX);
    };
    auto describe = [this](uint64_t grown) -> std::vector<GrowthBufferDesc> {
        GrowthBufferDesc desc = {
            .desc = {.size = grown * sizeof(GpuDirectLight), .usage = RhiBufferUsage::Storage | RhiBufferUsage::TransferSrc, .memory = RhiMemoryUsage::CpuToGpu, .debugName = "directlights"},
            .mapped = true,
        };
        return std::vector<GrowthBufferDesc>(slots.size(), desc);
    };
    auto install = [this, frame](uint64_t grown, std::vector<GrownBuffer>& made) {
        for (size_t i = 0; i < slots.size(); i++) {
            if (slots[i].buffer != nullptr) {
                // Frames in flight may still read the old one.
                deletionQueue->deferBuffer(frame, slots[i].buffer);
            }
            slots[i] = {.buffer = made[i].buffer, .mapped = static_cast<GpuDirectLight*>(made[i].mapped)};
        }
        capacity = (uint32_t) grown;
    };
    if (capacity == 0) {
        auto first = grownCapacity(needed);
        auto made = BufferGrowth::makeNow(device, describe(first));
        if (!BufferGrowth::complete(made)) {
            BufferGrowth::destroyBuffers(device, made);
            return;
        }
        install(first, made);
        return;
    }
    growth.update(device, needed, capacity, grownCapacity, describe, install);
}

auto DirectLights::import(FrameGraph& fg, uint32_t frameContext, const std::shared_ptr<const std::vector<RenderLight>>& lights, uint64_t frame) -> FgBufferHandle {
    ensureCapacity((uint32_t) lights->size(), frame);
    auto& slot = slots[frameContext];
    // Short only when the device couldn't make a larger buffer, which the growth reported.
    used = std::min((uint32_t) lights->size(), capacity);
    if (slot.written != lights) {
        slot.mapped[0] = {};
        for (uint32_t i = 0; i < used; i++) {
            slot.mapped[i] = gpuDirectLight((*lights)[i]);
        }
        slot.written = lights;
    }
    // The size in use, so a capture shows the lights there are.
    return fg.importBuffer("directLights", slot.buffer, {.size = (uint64_t) std::max(used, 1u) * sizeof(GpuDirectLight), .usage = RhiBufferUsage::Storage | RhiBufferUsage::TransferSrc});
}
