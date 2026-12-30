#pragma once

#include "drawlists.h"
#include "framegraph.h"
#include "geometrypass.h"
#include "pipelineregistry.h"
#include "rhitypes.h"

#include <array>
#include <cstdint>

// Blends the decals' surfaces into the G-buffer, after the last geometry pass and before the lighting pass, so a decal is lit once, with the
// surface it lies on. It draws the camera's decal draw lists of both occlusion phases with gbuffer.mesh (the geometry pass's position
// expression, gl_Position invariant) and decal.frag, tested against the finished depth and writing none.
//
// By the decal's opacity it mixes the base colour, roughness, metalness and occlusion. The surface keeps its normal, its instance, its mip
// level and its F0 (the last two are the targets' alphas, which the blend leaves alone).
class DecalPass {
public:
    // Uses the geometry pass's descriptor set layout, as the depth prepass does.
    auto init(PipelineRegistry& pipelines, RhiFormat depthFormat, RhiDescriptorSetLayout* geometrySetLayout) -> bool;

    // Onto the geometry pass's targets; returns them as they are after the decals. With occlusion, the late phase's draw lists are drawn too
    // and every meshlet is tested against the depth pyramid.
    auto addPass(
        FrameGraph& fg,
        const GeometryPassData& geometry,
        RhiExtent2D extent,
        const ChunkedList<GpuInstance>& instances,
        FgBufferHandle instanceBuffer,
        const DrawLists& lists,
        DrawLists::Handles drawHandles,
        const GpuScene& scene,
        RhiDescriptorSet* descriptorSet,
        FgTextureHandle hzb,
        bool occlusion) -> const GeometryPassData&;

    // Whether its pipelines have been created.
    auto ready() -> bool;

private:
    PipelineRegistry* registry = nullptr;
    std::array<PipelineHandle, 2> pipelines = {}; // single-sided, double-sided
};
