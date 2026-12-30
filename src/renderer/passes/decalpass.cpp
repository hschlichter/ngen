#include "decalpass.h"

#include "profilegpu.h"
#include "rendercvars.h"
#include "renderertypes.h"
#include "rhicommandbuffer.h"

auto DecalPass::init(PipelineRegistry& pipelineRegistry, RhiFormat depthFormat, RhiDescriptorSetLayout* geometrySetLayout) -> bool {
    registry = &pipelineRegistry;
    GraphicsPipelineRequest request = {
        .fragment = {.id = "shaders/decal.frag", .stage = RhiShaderStage::Fragment},
        .task = ShaderRef{.id = "shaders/meshlet.task", .stage = RhiShaderStage::Task},
        .mesh = ShaderRef{.id = "shaders/gbuffer.mesh", .stage = RhiShaderStage::Mesh},
        .descriptorSetLayouts = {geometrySetLayout},
        .pushConstant = {.stage = RhiShaderStage::Task | RhiShaderStage::Mesh, .offset = 0, .size = sizeof(MeshletPush)},
        .colorFormats = {RhiFormat::R8G8B8A8_UNORM, RhiFormat::R8G8B8A8_UNORM}, // gbuffer.albedo, gbuffer.material
        .depthFormat = depthFormat,
    };
    // Reversed-Z: at the surface's depth or in front of it.
    request.depth = {.testEnable = true, .writeEnable = false, .compareOp = RhiCompareOp::GreaterOrEqual};
    // The colours mixed by the shader's alpha, the opacity; the targets' own alphas kept.
    request.blend = {
        .enable = true,
        .srcAlpha = RhiBlendFactor::Zero,
        .dstAlpha = RhiBlendFactor::One,
    };
    request.raster.cullMode = RhiCullMode::Back;
    pipelines[0] = pipelineRegistry.registerGraphics("decal.pipeline.cullback", request, PipelineUse::AtStart);
    request.raster.cullMode = RhiCullMode::None;
    pipelines[1] = pipelineRegistry.registerGraphics("decal.pipeline.cullnone", request, PipelineUse::AtStart);
    return true;
}

auto DecalPass::addPass(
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
    bool occlusion) -> const GeometryPassData& {
    std::array<RhiPipeline*, 2> sidePipelines = {registry->get(pipelines[0]), registry->get(pipelines[1])};

    return fg.addPass<GeometryPassData>(
        "DecalPass",
        profile::Group::Geometry,
        [&](FrameGraphBuilder& builder, GeometryPassData& data) {
            data = geometry;
            data.albedo = builder.write(geometry.albedo, FgAccessFlags::ColorAttachment);
            data.material = builder.write(geometry.material, FgAccessFlags::ColorAttachment);
            data.depth = builder.write(geometry.depth, FgAccessFlags::DepthAttachment);
            builder.read(instanceBuffer, FgAccessFlags::StorageRead);
            builder.read(drawHandles.drawListWork, FgAccessFlags::IndirectRead | FgAccessFlags::StorageRead);
            builder.read(drawHandles.workItems, FgAccessFlags::StorageRead);
            // Its meshlets count as the camera's, with the geometry pass's.
            builder.write(drawHandles.meshletStats, FgAccessFlags::StorageWrite);
            builder.read(hzb, FgAccessFlags::ShaderRead);
            if (drawHandles.lodStates.valid()) {
                builder.read(drawHandles.lodStates, FgAccessFlags::StorageRead);
            }
            builder.setSideEffects(true);
        },
        [sidePipelines, extent, instances = &instances, &lists, drawHandles, &scene, descriptorSet, occlusion](FrameGraphContext& ctx, const GeometryPassData& data) {
            auto* cmd = ctx.cmd();
            std::array<RhiRenderingAttachmentInfo, 2> colorAtts = {{
                {
                    .texture = ctx.texture(data.albedo),
                    .state = RhiTextureState::ColorAttachment,
                    .clear = false,
                },
                {
                    .texture = ctx.texture(data.material),
                    .state = RhiTextureState::ColorAttachment,
                    .clear = false,
                },
            }};
            RhiRenderingAttachmentInfo depthAtt = {
                .texture = ctx.texture(data.depth),
                .state = RhiTextureState::DepthStencilAttachment,
                .clear = false,
            };
            RhiRenderingInfo info = {
                .extent = extent,
                .colorAttachments = {colorAtts.data(), colorAtts.size()},
                .depthAttachment = &depthAtt,
            };
            cmd->beginRendering(info);
            cmd->setViewport(extent);
            cmd->setScissor(extent);

            auto* drawListWork = ctx.buffer(drawHandles.drawListWork);
            uint32_t phases = occlusion ? 2 : 1;
            for (uint32_t phase = 0; phase < phases; phase++) {
                for (uint32_t side = 0; side < 2; side++) {
                    if (!scene.poolReady() || descriptorSet == nullptr) {
                        continue;
                    }
                    auto drawList = DrawLists::decalDrawList(side != 0, phase != 0);
                    auto* pip = sidePipelines[side];
                    cmd->bindPipeline(pip);
                    cmd->bindDescriptorSet(pip, 0, descriptorSet);
                    MeshletPush push = {.drawList = drawList, .flags = meshletFlagCount | (occlusion ? meshletFlagOcclusion : 0u)};
                    cmd->pushConstants(pip, RhiShaderStage::Task | RhiShaderStage::Mesh, 0, sizeof(push), &push);
                    PROFILE_GPU_ZONE(cmd, DrawLists::drawName(drawList), Geometry);
                    DrawLists::draw(cmd, drawListWork, drawList);
                    lists.report(ctx, drawList, *instances);
                }
            }
            cmd->endRendering();
        });
}

auto DecalPass::ready() -> bool {
    return registry->ready(pipelines);
}

namespace rendercvars {

cvar::Bool decals{"render.decals", true, "Decals: materials in UsdPreviewSurface's presence mode, blended into the surface behind them. Off leaves them out."};

} // namespace rendercvars
