#include "instancecullpass.h"

#include "deletionqueue.h"
#include "depthpyramid.h"
#include "gpuscene.h"
#include "lodgroups.h"
#include "rhicommandbuffer.h"
#include "rhidevice.h"

#include <array>
#include <format>

namespace {

enum class CullMode : uint32_t {
    Cull = 0,
    Scan = 1,
    Scatter = 2,
    Occlusion = 3,
    ClearHistory = 4,
    Layout = 5,
};

struct CullPush {
    uint32_t mode = 0;
    uint32_t phase = 0; // scan and scatter: 0 the first phase, 1 the second
};

constexpr std::array<RhiDescriptorBinding, 19> cullBindings = {{
    {.binding = 0, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},         // params
    {.binding = 1, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},         // instances
    {.binding = 2, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},         // mesh table
    {.binding = 3, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},         // visibility
    {.binding = 4, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},         // group counters
    {.binding = 5, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},         // group offsets
    {.binding = 6, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},         // commands
    {.binding = 7, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},         // totals / counts
    {.binding = 8, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},         // cull reason per view
    {.binding = 9, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},         // LOD-group states
    {.binding = 10, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},        // LOD-group residency
    {.binding = 11, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},        // meshlet counts, zeroed by the scan
    {.binding = 12, .type = RhiDescriptorType::CombinedImageSampler, .stage = RhiShaderStage::Compute}, // depth pyramid
    {.binding = 13, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},        // occlusion history
    {.binding = 14, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},        // the draw lists' draws
    {.binding = 15, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},        // meshlet work items
    {.binding = 16, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},        // the workgroups' boxes
    {.binding = 17, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},        // the draw records (the models)
    {.binding = 18, .type = RhiDescriptorType::StorageBuffer, .stage = RhiShaderStage::Compute},        // cluster depth records
}};

struct CullPassData {
    FgBufferHandle residency;
    FgBufferHandle visibility;
    FgBufferHandle cullPlanes;
    FgBufferHandle groupCounters;
};

struct ScanPassData {
    FgBufferHandle groupOffsets;
    FgBufferHandle counts;
    FgBufferHandle meshletStats;
    FgBufferHandle drawListWork;
};

struct ScatterPassData {
    FgBufferHandle commands;
    FgBufferHandle counts;
    FgBufferHandle workItems;
};

struct ClearPassData {
    FgBufferHandle history;
};

struct OcclusionPassData {
    FgBufferHandle visibility;
    FgBufferHandle cullPlanes;
    FgBufferHandle groupCounters;
    FgBufferHandle history;
};

} // namespace

auto InstanceCullPass::init(RhiDevice* device, PipelineRegistry& pipelines) -> bool {
    registry = &pipelines;
    setLayout = device->createDescriptorSetLayout(cullBindings);
    device->setDebugName(setLayout, "cull.setlayout");
    ComputePipelineRequest request = {
        .shader = {.id = "shaders/instancecull.comp", .stage = RhiShaderStage::Compute},
        .descriptorSetLayouts = {setLayout},
        .pushConstant = {.stage = RhiShaderStage::Compute, .offset = 0, .size = sizeof(CullPush)},
    };
    pipelineHandle = pipelines.registerCompute("cull.pipeline", request, PipelineUse::AtStart);
    return true;
}

auto InstanceCullPass::destroy(RhiDevice* device) -> void {
    if (pool != nullptr) {
        device->freeDescriptorSets(pool, sets);
        device->destroyDescriptorPool(pool);
    }
    device->destroyDescriptorSetLayout(setLayout);
}

auto InstanceCullPass::rebuildDescriptors(RhiDevice* device, const DrawLists& lists, const GpuScene& scene, const LodGroups& lodGroups, const DepthPyramid& pyramid, DeletionQueue& deletionQueue, uint64_t frame)
    -> void {
    if (pool != nullptr) {
        deletionQueue.defer(frame, [device, oldPool = pool, oldSets = sets] {
            device->freeDescriptorSets(oldPool, oldSets);
            device->destroyDescriptorPool(oldPool);
        });
        pool = nullptr;
        sets.clear();
    }
    if (scene.instanceBuffer() == nullptr || scene.meshTableBuffer() == nullptr || pyramid.texture() == nullptr) {
        return;
    }
    auto slotCount = lists.frameContexts();
    pool = device->createDescriptorPool(slotCount, cullBindings);
    device->setDebugName(pool, "cull.sets.pool");
    sets.assign(slotCount, nullptr);
    device->allocateDescriptorSets(pool, setLayout, sets);
    for (uint32_t i = 0; i < slotCount; i++) {
        device->setDebugName(sets[i], std::format("cull.set.slot{}", i).c_str());
    }
    for (uint32_t i = 0; i < slotCount; i++) {
        auto buffers = lists.slotBuffers(i);
        // Before the first mesh is placed there are no cluster depth records, and no instance's mesh is in the pool to read them: the mesh
        // table stands in.
        auto* clusterDepths = scene.clusterDepthBuffer() != nullptr ? scene.clusterDepthBuffer() : scene.meshTableBuffer();
        std::array<RhiDescriptorWrite, 19> writes = {{
            {.binding = 0, .type = RhiDescriptorType::StorageBuffer, .buffer = buffers.params},
            // The culling records, after the draw records.
            {.binding = 1, .type = RhiDescriptorType::StorageBuffer, .buffer = scene.instanceBuffer(), .bufferOffset = scene.cullRecordsOffset(), .bufferRange = scene.cullRecordsBytes()},
            {.binding = 2, .type = RhiDescriptorType::StorageBuffer, .buffer = scene.meshTableBuffer()},
            {.binding = 3, .type = RhiDescriptorType::StorageBuffer, .buffer = buffers.visibility},
            {.binding = 4, .type = RhiDescriptorType::StorageBuffer, .buffer = buffers.groupCounters},
            {.binding = 5, .type = RhiDescriptorType::StorageBuffer, .buffer = buffers.groupOffsets},
            {.binding = 6, .type = RhiDescriptorType::StorageBuffer, .buffer = buffers.commands},
            {.binding = 7, .type = RhiDescriptorType::StorageBuffer, .buffer = buffers.counts},
            {.binding = 8, .type = RhiDescriptorType::StorageBuffer, .buffer = buffers.cullPlanes},
            {.binding = 9, .type = RhiDescriptorType::StorageBuffer, .buffer = lodGroups.stateBuffer()},
            {.binding = 10, .type = RhiDescriptorType::StorageBuffer, .buffer = lodGroups.residencyBuffer()},
            {.binding = 11, .type = RhiDescriptorType::StorageBuffer, .buffer = buffers.meshletStats},
            {.binding = 12, .type = RhiDescriptorType::CombinedImageSampler, .texture = pyramid.texture(), .sampler = pyramid.sampler()},
            {.binding = 13, .type = RhiDescriptorType::StorageBuffer, .buffer = lists.historyBuffer()},
            {.binding = 14, .type = RhiDescriptorType::StorageBuffer, .buffer = buffers.drawListWork},
            {.binding = 15, .type = RhiDescriptorType::StorageBuffer, .buffer = buffers.workItems},
            {.binding = 16, .type = RhiDescriptorType::StorageBuffer, .buffer = buffers.groupBounds},
            // The draw records, before the culling records: a cluster-LOD instance's depth range reads its model.
            {.binding = 17, .type = RhiDescriptorType::StorageBuffer, .buffer = scene.instanceBuffer(), .bufferOffset = 0, .bufferRange = scene.cullRecordsOffset()},
            {.binding = 18, .type = RhiDescriptorType::StorageBuffer, .buffer = clusterDepths},
        }};
        device->updateDescriptorSet(sets[i], writes);
    }
}

auto InstanceCullPass::addPasses(FrameGraph& fg, DrawLists& lists, const DrawLists::Handles& handles, const LodGroups::Handles& lodHandles, FgBufferHandle instanceBuffer, FgTextureHandle hzb, uint32_t groupCount, uint32_t frameContext)
    -> void {
    auto* pip = registry->get(pipelineHandle);
    auto* set = frameContext < sets.size() ? sets[frameContext] : nullptr;
    auto dispatchMode = [pip, set](FrameGraphContext& ctx, CullMode mode, uint32_t phase, uint32_t groups) {
        auto* cmd = ctx.cmd();
        cmd->bindPipeline(pip);
        cmd->bindDescriptorSet(pip, 0, set);
        CullPush push = {.mode = (uint32_t) mode, .phase = phase};
        cmd->pushConstants(pip, RhiShaderStage::Compute, 0, sizeof(push), &push);
        cmd->dispatch(groups, 1, 1);
    };

    // 0. A new history buffer starts cleared: nothing was seen last frame.
    if (lists.historyNeedsClear()) {
        auto historyGroups = DrawLists::groupCountFor(lists.instanceCapacity());
        fg.addPass<ClearPassData>(
            "CullHistoryClear",
            profile::Group::Culling,
            [&](FrameGraphBuilder& builder, ClearPassData& data) {
                builder.read(hzb, FgAccessFlags::ShaderRead);
                data.history = builder.write(handles.history, FgAccessFlags::StorageWrite);
                builder.setSideEffects(true);
            },
            [dispatchMode, historyGroups](FrameGraphContext& ctx, const ClearPassData&) { dispatchMode(ctx, CullMode::ClearHistory, 0, historyGroups); });
        lists.historyCleared();
    }

    // 1. The LOD-group level test and frustum test per instance and view, the first phase from the history; per-workgroup counters.
    fg.addPass<CullPassData>(
        "InstanceCull",
        profile::Group::Culling,
        [&](FrameGraphBuilder& builder, CullPassData& data) {
            builder.read(handles.params, FgAccessFlags::StorageRead);
            builder.read(handles.groupBounds, FgAccessFlags::StorageRead);
            builder.read(instanceBuffer, FgAccessFlags::StorageRead);
            builder.read(lodHandles.states, FgAccessFlags::StorageRead);
            builder.read(handles.history, FgAccessFlags::StorageRead);
            builder.read(hzb, FgAccessFlags::ShaderRead);
            data.residency = builder.write(lodHandles.residency, FgAccessFlags::StorageWrite);
            data.visibility = builder.write(handles.visibility, FgAccessFlags::StorageWrite);
            data.cullPlanes = builder.write(handles.cullPlanes, FgAccessFlags::StorageWrite);
            data.groupCounters = builder.write(handles.groupCounters, FgAccessFlags::StorageWrite);
        },
        [dispatchMode, groupCount](FrameGraphContext& ctx, const CullPassData&) { dispatchMode(ctx, CullMode::Cull, 0, groupCount); });

    // 2. Exclusive prefix over the workgroups, a workgroup per counter: start offsets, draw counts and statistics.
    fg.addPass<ScanPassData>(
        "InstanceCullScan",
        profile::Group::Culling,
        [&](FrameGraphBuilder& builder, ScanPassData& data) {
            builder.read(handles.params, FgAccessFlags::StorageRead);
            builder.read(handles.groupCounters, FgAccessFlags::StorageRead);
            builder.read(hzb, FgAccessFlags::ShaderRead);
            data.groupOffsets = builder.write(handles.groupOffsets, FgAccessFlags::StorageWrite);
            data.counts = builder.write(handles.counts, FgAccessFlags::StorageWrite);
        },
        [dispatchMode](FrameGraphContext& ctx, const ScanPassData&) { dispatchMode(ctx, CullMode::Scan, 0, DrawLists::counterCount); });

    // 2b. The draw lists laid out in the work items from the totals: each draw list's draw; the meshlet counts zeroed for the mesh passes.
    fg.addPass<ScanPassData>(
        "InstanceCullLayout",
        profile::Group::Culling,
        [&](FrameGraphBuilder& builder, ScanPassData& data) {
            builder.read(handles.params, FgAccessFlags::StorageRead);
            builder.read(hzb, FgAccessFlags::ShaderRead);
            data.counts = builder.write(handles.counts, FgAccessFlags::StorageWrite);
            data.meshletStats = builder.write(handles.meshletStats, FgAccessFlags::StorageWrite);
            data.drawListWork = builder.write(handles.drawListWork, FgAccessFlags::StorageWrite);
        },
        [dispatchMode](FrameGraphContext& ctx, const ScanPassData&) { dispatchMode(ctx, CullMode::Layout, 0, 1); });

    // 3. Ordered writes: each command lands at its workgroup's offset plus the local prefix.
    fg.addPass<ScatterPassData>(
        "InstanceCullScatter",
        profile::Group::Culling,
        [&](FrameGraphBuilder& builder, ScatterPassData& data) {
            builder.read(handles.params, FgAccessFlags::StorageRead);
            builder.read(instanceBuffer, FgAccessFlags::StorageRead);
            builder.read(handles.visibility, FgAccessFlags::StorageRead);
            builder.read(handles.groupOffsets, FgAccessFlags::StorageRead);
            // The workgroup's own counters: which draw lists it has nothing in.
            builder.read(handles.groupCounters, FgAccessFlags::StorageRead);
            builder.read(hzb, FgAccessFlags::ShaderRead);
            builder.read(handles.drawListWork, FgAccessFlags::StorageRead);
            data.commands = builder.write(handles.commands, FgAccessFlags::StorageWrite);
            // The scan's totals, to which it adds the draw records it dropped past their draw list's end.
            data.counts = builder.write(handles.counts, FgAccessFlags::StorageWrite);
            data.workItems = builder.write(handles.workItems, FgAccessFlags::StorageWrite);
        },
        [dispatchMode, groupCount](FrameGraphContext& ctx, const ScatterPassData&) { dispatchMode(ctx, CullMode::Scatter, 0, groupCount); });
}

auto InstanceCullPass::addLatePasses(FrameGraph& fg, const DrawLists::Handles& handles, FgBufferHandle instanceBuffer, FgTextureHandle hzb, uint32_t groupCount, uint32_t frameContext) -> void {
    auto* pip = registry->get(pipelineHandle);
    auto* set = frameContext < sets.size() ? sets[frameContext] : nullptr;
    auto dispatchMode = [pip, set](FrameGraphContext& ctx, CullMode mode, uint32_t phase, uint32_t groups) {
        auto* cmd = ctx.cmd();
        cmd->bindPipeline(pip);
        cmd->bindDescriptorSet(pip, 0, set);
        CullPush push = {.mode = (uint32_t) mode, .phase = phase};
        cmd->pushConstants(pip, RhiShaderStage::Compute, 0, sizeof(push), &push);
        cmd->dispatch(groups, 1, 1);
    };

    // 1. The camera's frustum-visible instances against the depth pyramid; the history for the next frame; the late phase's counters.
    fg.addPass<OcclusionPassData>(
        "InstanceCullOcclusion",
        profile::Group::Culling,
        [&](FrameGraphBuilder& builder, OcclusionPassData& data) {
            builder.read(handles.params, FgAccessFlags::StorageRead);
            builder.read(instanceBuffer, FgAccessFlags::StorageRead);
            builder.read(hzb, FgAccessFlags::ShaderRead);
            data.visibility = builder.write(handles.visibility, FgAccessFlags::StorageWrite);
            data.cullPlanes = builder.write(handles.cullPlanes, FgAccessFlags::StorageWrite);
            data.groupCounters = builder.write(handles.groupCounters, FgAccessFlags::StorageWrite);
            data.history = builder.write(handles.history, FgAccessFlags::StorageWrite);
        },
        [dispatchMode, groupCount](FrameGraphContext& ctx, const OcclusionPassData&) { dispatchMode(ctx, CullMode::Occlusion, 1, groupCount); });

    // 2. The late phase's offsets, draw counts and occlusion count.
    fg.addPass<ScanPassData>(
        "InstanceCullLateScan",
        profile::Group::Culling,
        [&](FrameGraphBuilder& builder, ScanPassData& data) {
            builder.read(handles.params, FgAccessFlags::StorageRead);
            builder.read(handles.groupCounters, FgAccessFlags::StorageRead);
            builder.read(hzb, FgAccessFlags::ShaderRead);
            data.groupOffsets = builder.write(handles.groupOffsets, FgAccessFlags::StorageWrite);
            data.counts = builder.write(handles.counts, FgAccessFlags::StorageWrite);
        },
        [dispatchMode](FrameGraphContext& ctx, const ScanPassData&) { dispatchMode(ctx, CullMode::Scan, 1, DrawLists::counterCount); });

    // 2b. The late draw lists laid out after the first phase's.
    fg.addPass<ScanPassData>(
        "InstanceCullLateLayout",
        profile::Group::Culling,
        [&](FrameGraphBuilder& builder, ScanPassData& data) {
            builder.read(handles.params, FgAccessFlags::StorageRead);
            builder.read(hzb, FgAccessFlags::ShaderRead);
            data.counts = builder.write(handles.counts, FgAccessFlags::StorageWrite);
            data.drawListWork = builder.write(handles.drawListWork, FgAccessFlags::StorageWrite);
        },
        [dispatchMode](FrameGraphContext& ctx, const ScanPassData&) { dispatchMode(ctx, CullMode::Layout, 1, 1); });

    // 3. The late draw lists' commands.
    fg.addPass<ScatterPassData>(
        "InstanceCullLateScatter",
        profile::Group::Culling,
        [&](FrameGraphBuilder& builder, ScatterPassData& data) {
            builder.read(handles.params, FgAccessFlags::StorageRead);
            builder.read(instanceBuffer, FgAccessFlags::StorageRead);
            builder.read(handles.visibility, FgAccessFlags::StorageRead);
            builder.read(handles.groupOffsets, FgAccessFlags::StorageRead);
            // The workgroup's own counters: which draw lists it has nothing in.
            builder.read(handles.groupCounters, FgAccessFlags::StorageRead);
            builder.read(hzb, FgAccessFlags::ShaderRead);
            builder.read(handles.drawListWork, FgAccessFlags::StorageRead);
            data.commands = builder.write(handles.commands, FgAccessFlags::StorageWrite);
            data.counts = builder.write(handles.counts, FgAccessFlags::StorageWrite);
            data.workItems = builder.write(handles.workItems, FgAccessFlags::StorageWrite);
        },
        [dispatchMode, groupCount](FrameGraphContext& ctx, const ScatterPassData&) { dispatchMode(ctx, CullMode::Scatter, 1, groupCount); });
}

auto InstanceCullPass::ready() -> bool {
    std::array<PipelineHandle, 1> handles = {pipelineHandle};
    return registry->ready(handles);
}
