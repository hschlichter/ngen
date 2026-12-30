#pragma once

#include "buffergrowth.h"
#include "framegraphresource.h"
#include "renderworld.h"

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <vector>

class DeletionQueue;
class FrameGraph;
class RhiBuffer;
class RhiDevice;

// One direct light as shaders/lighting.frag reads it (std430).
struct alignas(16) GpuDirectLight {
    glm::vec4 directionOrPosition = glm::vec4(0.0f); // w = 0: the unit direction towards a sun; w = 1: a point's position, world metres
    glm::vec4 strengthAndSize = glm::vec4(0.0f);     // rgb = lightStrength; w = the sine of a sun's angular radius, or the distance under which a point gets no stronger
};
static_assert(sizeof(GpuDirectLight) == 32);
static_assert(offsetof(GpuDirectLight, strengthAndSize) == 16);

// The closest a point's falloff takes a surface to be, metres: its radius, and at least this.
inline constexpr float minPointDistance = 0.01f;

auto gpuDirectLight(const RenderLight& light) -> GpuDirectLight;

// The frame's direct lights on the GPU, in FrameLights' order, so an index there is one here (src/renderer/README.md, "Lights"). A buffer per
// frame context, written on the CPU once its fence has passed and only when the list changed; no upload pass. They grow together, on the
// render thread: a light is 32 bytes. Never empty: a frame without lights binds one zeroed element, which its count of 0 leaves unread.
class DirectLights {
public:
    // False when the device couldn't make the buffers: there is nothing to import then.
    auto init(RhiDevice* device, uint32_t frameContexts, DeletionQueue* deletionQueue) -> bool;
    auto destroy() -> void;

    // Writes the lights into the context's buffer, grown to hold them, and imports it. `count` is how many it holds: fewer than given when
    // the buffers couldn't grow, and then the list's first ones.
    auto import(FrameGraph& fg, uint32_t frameContext, const std::shared_ptr<const std::vector<RenderLight>>& lights, uint64_t frame) -> FgBufferHandle;
    auto count() const -> uint32_t { return used; }
    auto growthStatus() const -> GrowthStatus { return growth.statusOf(capacity, used); }

private:
    struct Slot {
        RhiBuffer* buffer = nullptr;
        GpuDirectLight* mapped = nullptr;
        std::shared_ptr<const std::vector<RenderLight>> written; // the list the buffer holds
    };
    auto ensureCapacity(uint32_t needed, uint64_t frame) -> void;

    RhiDevice* device = nullptr;
    DeletionQueue* deletionQueue = nullptr;
    uint32_t capacity = 0;
    uint32_t used = 0;
    BufferGrowth growth{"directlights", BufferGrowth::Behind::GrowNow};
    std::vector<Slot> slots; // by frame context
};
