#pragma once

#include "buffergrowth.h"
#include "framegraphresource.h"
#include "material.h"
#include "mesh.h"
#include "renderworld.h"
#include "rhitypes.h"
#include "scenehandles.h"
#include "scenetypes.h"

#include <cstdint>
#include <deque>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <unordered_map>
#include <vector>

class DeletionQueue;
class FrameGraph;
class GpuUploader;
class RhiCommandBuffer;
class RhiDevice;

struct GpuInstance {
    MeshHandle mesh;
    MaterialHandle material;
    uint32_t prim = 0; // PrimHandle::index of the source prim, for the render debugger
    glm::mat4 transform;
    // Submesh index range and meshlets within the mesh: every view draws the submesh.
    uint32_t indexOffset = 0;
    uint32_t indexCount = 0;
    uint32_t meshletOffset = 0;
    uint32_t meshletCount = 0;
    bool doubleSided = false; // drawn with the cull-none pipeline
    bool cutout = false;      // its material is cutout: drawn by the cutout pipelines
    bool decal = false;       // its material is a decal: drawn by the decal pass alone
    uint32_t lodLevel = 0;    // the drawn level + 1 of the LOD root above it, 0 under none (RenderMeshInstance::lodLevel)
    uint32_t lodDepth = 0;    // RenderMeshInstance::lodDepth, for the LOD level view
    uint32_t lodGroup = 0;    // its LOD group + 1, 0 for none: drawn while the group picks lodLevel - 1
    uint32_t streamRoot = 0;  // RenderMeshInstance::streamRoot, for the streaming view
    AABB worldBounds;         // culling input, the submesh's box; invalid bounds are always visible
    bool alive = false;       // a dead slot is never drawn
};

// Flags in GpuInstanceRecord::flags (bit 0 is free).
inline constexpr uint32_t gpuInstanceDoubleSided = 1u << 1; // cull-none pipeline bucket
inline constexpr uint32_t gpuInstanceBoundsValid = 1u << 2; // otherwise never culled
inline constexpr uint32_t gpuInstanceCutout = 1u << 3;      // cutout pipeline bucket
inline constexpr uint32_t gpuInstanceDecal = 1u << 4;       // decal pipeline bucket

// One entry of the GPU instance buffer (std430, stride 128), read by the task and mesh shaders
// and by the culling passes. material indexes the material table, mesh the mesh table;
// meshletOffset (from the mesh's first) and meshletCount are the submesh's meshlets, triangleCount its triangles.
struct GpuInstanceRecord {
    glm::mat4 model;
    uint32_t material = 0;
    uint32_t mesh = 0;
    uint32_t meshletOffset = 0;
    uint32_t meshletCount = 0;
    glm::vec3 boundsMin = glm::vec3(0.0f);
    uint32_t flags = 0;
    glm::vec3 boundsMax = glm::vec3(0.0f);
    uint32_t lodLevel = 0; // GpuInstance::lodLevel, for the LOD level view and the level test
    uint32_t lodGroup = 0; // GpuInstance::lodGroup
    uint32_t triangleCount = 0;
    uint32_t streamRoot = 0; // GpuInstance::streamRoot
    uint32_t lodDepth = 0;   // GpuInstance::lodDepth, for the LOD level view
};
static_assert(sizeof(GpuInstanceRecord) == 128);

// What the culling passes read of an instance (std430, stride 48), kept in the instance buffer after the draw records (GpuScene::
// cullRecordsOffset): a third of the record, so the passes that visit every slot fetch a third of the memory. lod: lodLevel in bits 0-7,
// lodGroup in bits 8-31.
struct GpuCullRecord {
    glm::vec3 boundsMin = glm::vec3(0.0f);
    uint32_t flags = 0;
    glm::vec3 boundsMax = glm::vec3(0.0f);
    uint32_t lod = 0;
    uint32_t mesh = 0;
    uint32_t meshletOffset = 0;
    uint32_t meshletCount = 0;
    uint32_t triangleCount = 0;
};
static_assert(sizeof(GpuCullRecord) == 48);

// One entry of the GPU mesh table (std430, stride 16), indexed by MeshHandle::index: where the mesh's vertices start in the vertex pools
// (its meshlet vertex indices are mesh-local) and its meshlets in the meshlet pool. A mesh outside the pool has meshletCount 0 and is
// never drawn.
struct GpuMeshEntry {
    int32_t vertexOffset = 0;
    uint32_t meshletOffset = 0;
    uint32_t meshletCount = 0;
    uint32_t triangleCount = 0;
};
static_assert(sizeof(GpuMeshEntry) == 16);

// One meshlet in the meshlet pool (std430, stride 32): its vertices at vertexOffset in the meshlet vertex pool and its triangles at
// triangleOffset in the meshlet triangle pool (both pool positions), the counts as vertexCount | triangleCount << 8, the normal cone as four
// signed bytes (axis xyz, cutoff), and the bounding sphere in the mesh's space.
struct GpuMeshlet {
    uint32_t vertexOffset = 0;
    uint32_t triangleOffset = 0;
    uint32_t counts = 0;
    uint32_t cone = 0;
    glm::vec3 center = glm::vec3(0.0f);
    float radius = 0.0f;
};
static_assert(sizeof(GpuMeshlet) == 32);

// One entry of the GPU material table (std430, stride 176). baseColorTexture is a slot in
// the geometry descriptor set's texture array; slot 0 is the fallback texture. A cutout
// material (opacityThreshold > 0) is drawn where its opacity reaches the threshold
// (shaders/cutout.glsl). The opacity channel selects one component of the sample.
struct GpuMaterial {
    uint32_t baseColorTexture = 0;
    uint32_t opacityTexture = 0;
    uint32_t opacityInfo = 0;
    float opacityThreshold = 0.0f;
    glm::vec4 baseColorScale = glm::vec4(1.0f);
    glm::vec4 baseColorBias = glm::vec4(0.0f);
    glm::vec3 uvRow0 = {1.0f, 0.0f, 0.0f};
    float opacityScale = 1.0f;
    glm::vec3 uvRow1 = {0.0f, 1.0f, 0.0f};
    float opacityBias = 0.0f;
    glm::vec4 surface = {0.5f, 0.0f, 1.0f, 0.04f};
    glm::uvec3 scalarTextures = glm::uvec3(0);
    uint32_t channels = 0;
    glm::vec3 scalarScale = glm::vec3(1.0f);
    uint32_t normalTexture = 0;
    glm::vec3 scalarBias = glm::vec3(0.0f);
    uint32_t hasNormal = 0;
    glm::vec4 normalScale = glm::vec4(1.0f);
    glm::vec4 normalBias = glm::vec4(0.0f);
};
static_assert(sizeof(GpuMaterial) == 176);
static_assert(offsetof(GpuMaterial, scalarTextures) == 96);
static_assert(offsetof(GpuMaterial, normalTexture) == 124);
static_assert(offsetof(GpuMaterial, normalScale) == 144);
static_assert(offsetof(GpuMaterial, surface) == 80);
static_assert(offsetof(GpuMaterial, opacityScale) == 60);
static_assert(offsetof(GpuMaterial, opacityBias) == 76);

struct TextureSlot {
    RhiTexture* texture = nullptr;
    TextureAddress address;
};

struct TextureBinding {
    uint32_t users = 0;
    uint32_t slot = 0;
};

// A texture on the GPU, keyed by TextureHandle::index.
struct GpuTextureInfo {
    RhiTexture* texture = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mipLevels = 1;
    uint64_t bytes = 0; // all levels
    RhiFormat format = RhiFormat::Undefined;
    TextureForm form = TextureForm::Generated;
    bool ready = false;
    std::map<TextureAddress, TextureBinding> bindings;
};

// Where one mesh lives in the geometry pool: its vertices, its meshlets, and their vertex indices and triangles. Meshlet vertex indices
// are mesh-local; vertexOffset rebases them.
struct GpuMeshRange {
    int32_t vertexOffset = 0;
    uint32_t vertexCount = 0;
    uint32_t meshletOffset = 0;
    uint32_t meshletCount = 0;
    uint32_t meshletVertexOffset = 0;
    uint32_t meshletVertexCount = 0;
    uint32_t meshletTriangleOffset = 0;
    uint32_t meshletTriangleCount = 0; // the mesh's triangles
    uint64_t vertexBytes = 0;          // Vertex plus position stream, for the render debugger
    uint64_t meshletBytes = 0;         // meshlets, their vertex indices and triangles
};

// Ranges in a buffer measured in elements: first fit from a free list, neighbouring free ranges merged.
class PoolAllocator {
public:
    // The first element of a range of `count`; nullopt when the capacity has no room.
    auto allocate(uint64_t count) -> std::optional<uint64_t>;
    auto free(uint64_t first, uint64_t count) -> void;
    // Adds [old capacity, capacity) to the free list.
    auto grow(uint64_t capacity) -> void;
    auto capacity() const -> uint64_t { return total; }
    auto used() const -> uint64_t { return inUse; }

private:
    std::map<uint64_t, uint64_t> freeRanges; // first element to count
    uint64_t total = 0;
    uint64_t inUse = 0;
};

// The scene's GPU tables (src/renderer/README.md), changed incrementally:
//   - the geometry pool: vertices, positions, meshlets, meshlet vertex indices and triangles; ranges per mesh, allocated and freed as
//     meshes come and go, grown by copy;
//   - the mesh table, indexed by MeshHandle::index, for the culling passes;
//   - one image per TextureHandle, with one slot per active wrap pair after upload,
//   - the material table, an entry per MaterialHandle;
//   - the instance buffer, a record per instance slot.
// Changes queue uploads; recordUploads copies them in the frame's command buffer, within a byte budget, with barriers against the
// frames before (on one queue, a barrier covers earlier submissions), so nothing waits. flushUploads does the same on the uploader's
// command buffer and waits, for start-up.
class GpuScene {
public:
    static constexpr uint32_t maxTextures = 1024;
    // Slot 0 is the fallback texture (no material, a slot past the limit); slot 1 a white 1x1, sampled while a texture is still uploading.
    static constexpr uint32_t fallbackSlot = 0;
    static constexpr uint32_t pendingSlot = 1;
    static constexpr uint64_t defaultUploadBudget = 64ull * 1024 * 1024;

    auto init(RhiDevice* device, uint32_t frameContexts, DeletionQueue* deletionQueue, RhiTexture* fallback, RhiTexture* pending) -> void;
    auto destroy() -> void;

    auto addMesh(MeshHandle handle, std::shared_ptr<const MeshDesc> mesh) -> void;
    auto removeMesh(MeshHandle handle) -> void;
    auto addTexture(TextureHandle handle, std::shared_ptr<const TextureDesc> texture, uint64_t frame) -> void;
    auto removeTexture(TextureHandle handle, uint64_t frame) -> void;
    auto setMaterial(MaterialHandle handle, const MaterialDesc& material) -> void;
    auto removeMaterial(MaterialHandle handle) -> void;

    // Once per frame, before the frame graph is built: meshes waiting for room in the pool are placed if removals freed some, textures
    // whose last level the previous frames copied take their slots, and the materials using them are patched. True when the texture slots or any table buffer changed, so the descriptor sets naming them are
    // rewritten.
    auto beginFrame(uint64_t frame) -> bool;
    // Adds the SceneUpload pass when uploads are queued.
    auto addUploadPass(FrameGraph& fg, uint64_t frame, uint32_t frameContext) -> void;
    // Records every queued upload on the uploader's command buffer and waits. Start-up only.
    auto flushUploads(GpuUploader& uploader, uint64_t frame) -> void;
    auto pendingUploads() const -> size_t { return queue.size(); }
    // Nothing queued, no texture waiting for its slot, no grown buffer waiting for its copy: what was applied is on the GPU.
    auto idle() const -> bool;
    auto pendingBytes() const -> uint64_t;
    auto setUploadBudget(uint64_t bytes) -> void { uploadBudget = bytes; }
    // The most each geometry pool buffer may take, in bytes; 0 for the device's largest buffer. A mesh that doesn't fit waits, undrawn,
    // until meshes removed make room for it.
    auto setGeometryLimit(uint64_t bytes) -> void { geometryLimit = bytes; }
    // Each pool in its elements: what the limit holds, the capacity, what is used.
    struct PoolUse {
        uint64_t limit = 0;
        uint64_t capacity = 0;
        uint64_t used = 0;
    };
    struct GeometryPoolStats {
        uint64_t limitBytes = 0; // per pool buffer
        PoolUse vertices;
        PoolUse meshlets;
        PoolUse meshletVertices;
        PoolUse meshletTriangles;
        uint32_t waitingMeshes = 0; // didn't fit, not drawn
        uint64_t waitingBytes = 0;
    };
    auto geometryPoolStats() const -> GeometryPoolStats;
    // The upload queue: what waits to be copied to the GPU, the per-frame budget, and the last SceneUpload pass's share.
    struct UploadStats {
        uint32_t queued = 0;
        uint64_t queuedBytes = 0;
        uint64_t budget = 0;
        uint32_t lastUploads = 0; // in the last record
        uint64_t lastBytes = 0;
        uint64_t lastFrame = 0;           // the frame of that record
        uint64_t totalBytes = 0;          // every upload so far
        uint32_t texturesWaitingSlot = 0; // every level copied, slot assigned at the next beginFrame
        uint32_t instanceRecords = 0;     // the last instance upload: records and copy regions
        uint32_t instanceRegions = 0;
    };
    auto uploadStats() const -> UploadStats;
    auto uploadBudgetBytes() const -> uint64_t { return uploadBudget; }

    auto meshRange(uint32_t meshIndex) const -> const GpuMeshRange*;
    auto meshRanges() const -> const std::unordered_map<uint32_t, GpuMeshRange>& { return meshes; }
    auto vertexBuffer() const -> RhiBuffer* { return vertices.buffer; }
    auto positionBuffer() const -> RhiBuffer* { return positions.buffer; }
    auto meshletBuffer() const -> RhiBuffer* { return meshlets.buffer; }
    auto meshletBytes() const -> uint64_t { return meshlets.bytes(); }
    auto meshletVertexBuffer() const -> RhiBuffer* { return meshletVertices.buffer; }
    auto meshletTriangleBuffer() const -> RhiBuffer* { return meshletTriangles.buffer; }
    // Every pool buffer exists once a mesh has been placed: before that the mesh passes have nothing to draw.
    auto poolReady() const -> bool;
    auto meshTableBuffer() const -> RhiBuffer* { return meshTable.buffer; }
    auto meshTableBytes() const -> uint64_t { return meshTable.bytes(); }
    auto poolVertexCapacity() const -> uint64_t { return vertexRanges.capacity(); }
    auto poolVertexUsed() const -> uint64_t { return vertexRanges.used(); }

    auto textures() const -> const std::unordered_map<uint32_t, GpuTextureInfo>& { return gpuTextures; }
    auto textureSlots() const -> std::span<const TextureSlot> { return slots; }
    auto materialBuffer() const -> RhiBuffer* { return materialTable.buffer; }
    auto materialTableBytes() const -> uint64_t { return materialTable.bytes(); }
    auto materialCount() const -> uint32_t { return (uint32_t) materialEntries.size(); }
    // The material table entry of a material; 0 (no material) when it has none.
    auto materialEntry(MaterialHandle handle) const -> uint32_t;
    // For the render debugger: the materials naming a texture, and counts over the materials.
    auto materialsUsingTexture(uint32_t textureIndex) const -> std::vector<uint32_t>;
    auto texturedMaterialCount() const -> uint32_t; // base colour from a texture bigger than 1x1
    auto cutoutMaterialCount() const -> uint32_t;
    auto decalMaterialCount() const -> uint32_t;

    // The instance buffer: a record per instance slot. updateInstances marks the changed slots for upload. growInstances, each frame, grows it
    // towards `count` slots (BufferGrowth): a grown buffer is a new one (instanceGeneration() changes) with the old records copied in.
    // Slots past instanceSlots() wait, dirty and undrawn, until the growth is ready.
    auto updateInstances(const ChunkedList<GpuInstance>& instances, std::span<const uint32_t> changedSlots, uint64_t frame) -> void;
    auto growInstances(uint32_t count, uint64_t frame) -> void { ensureInstanceCapacity(count, count, frame); }
    auto instanceSlots() const -> uint32_t { return instanceCapacity; }
    // The instance buffer's, the pool's and the tables' growths.
    auto growthStatus() const -> std::vector<GrowthStatus>;
    // Imports the instance buffer and, if anything is dirty, adds the InstanceUpload pass. Returns the handle the draw passes read.
    auto addInstanceUploadPasses(FrameGraph& fg, const ChunkedList<GpuInstance>& instances, uint32_t frameContext) -> FgBufferHandle;
    // Stores the access the instance buffer is left in for the next frame's import.
    auto afterExecute(const FrameGraph& fg) -> void;
    auto instanceBuffer() const -> RhiBuffer* { return instances; }
    auto instanceGeneration() const -> uint32_t { return generation; }
    // The draw records (GpuInstanceRecord) for every slot of the capacity, then the culling records (GpuCullRecord).
    auto instanceBufferBytes() const -> uint64_t { return cullRecordsOffset() + cullRecordsBytes(); }
    static auto instanceBufferBytesFor(uint64_t slots) -> uint64_t { return slots * (sizeof(GpuInstanceRecord) + sizeof(GpuCullRecord)); }
    auto cullRecordsOffset() const -> uint64_t { return (uint64_t) instanceCapacity * sizeof(GpuInstanceRecord); }
    auto cullRecordsBytes() const -> uint64_t { return (uint64_t) instanceCapacity * sizeof(GpuCullRecord); }

private:
    // A GPU buffer that grows by copy: a bigger one replaces it, and the copy from the old one is recorded before this frame's uploads.
    struct GrowableBuffer {
        RhiBuffer* buffer = nullptr;
        uint64_t capacity = 0; // bytes
        RhiBufferUsageFlags usage = {};
        RhiBufferState readState = RhiBufferState::StorageRead;
        const char* name = "";
        bool zeroed = false; // a table: the part past the old contents is zeroed when it grows
        // Waiting to be copied from, at the next record; the deletion queue takes it after. moveBytes is the old contents' size.
        RhiBuffer* moveFrom = nullptr;
        uint64_t moveBytes = 0;
        bool fresh = false; // created since the last record: nothing has written it yet

        auto bytes() const -> uint64_t { return capacity; }
    };
    struct Upload {
        enum class Kind : uint8_t {
            MeshVertices,
            MeshPositions,
            MeshMeshlets,
            MeshMeshletVertices,
            MeshMeshletTriangles,
            MeshEntry,
            MaterialEntry,
            TextureLevel,
        };
        Kind kind = Kind::MeshVertices;
        uint32_t handle = 0; // the mesh, material or texture
        uint32_t level = 0;
        uint64_t bytes = 0;
    };

    // Grows a table to at least `bytes`, doubling (BufferGrowth: ahead on a background job, or now when it is needed before that is ready).
    auto ensureTable(GrowableBuffer& target, BufferGrowth& growth, uint64_t bytes) -> void;
    // Makes `buffer` of `bytes` the target's: the old one is copied from at the next record (or goes, if nothing wrote it yet).
    auto swapIn(GrowableBuffer& target, RhiBuffer* buffer, uint64_t bytes) -> void;
    // The pool's parts, each a range allocator over its buffers.
    enum class Pool : uint8_t {
        Vertices, // the vertex and position buffers, which share ranges
        Meshlets,
        MeshletVertices,
        MeshletTriangles,
    };
    // Grows a pool's buffers to hold `needed` elements (BufferGrowth, as ensureTable), within the limit, and its ranges with them.
    auto updatePool(Pool pool, uint64_t needed) -> bool;
    // After updatePool replaced the pool's buffers: the room asked for is there, the waiting meshes are placed at the next frame's start.
    auto poolGrew(Pool pool) -> void;
    auto growthOf(Pool pool) -> BufferGrowth&;
    // A range of `count` elements in a pool, growing it within the limit; nullopt when it doesn't fit.
    auto allocateIn(Pool pool, uint64_t count) -> std::optional<uint64_t>;
    auto rangesOf(Pool pool) -> PoolAllocator&;
    auto poolBuffers() -> std::array<GrowableBuffer*, 7>;
    // Ranges for a mesh in the pool, growing it within the limit, and its uploads queued; false when it doesn't fit.
    auto placeMesh(MeshHandle handle, const std::shared_ptr<const MeshDesc>& mesh) -> bool;
    // The waiting meshes that fit now, in arrival order.
    auto placeWaitingMeshes() -> void;
    auto poolLimitBytes() const -> uint64_t;
    auto materialRecord(MaterialHandle handle) const -> GpuMaterial;
    auto queueMaterialEntry(uint32_t materialIndex) -> void;
    auto changeBindings(uint32_t index, const MaterialDesc& material, bool add) -> void;
    auto releaseSlot(uint32_t slot) -> void;
    auto assignSlots(uint32_t index) -> void;
    // Records queued uploads, at most `budget` bytes (and at least one upload); staging goes to `retire`.
    // A batch's staging: the upload ring's slot, or a buffer of its own (`own`), which record unmaps and retires after.
    struct Staging {
        RhiBuffer* buffer = nullptr;
        std::byte* mapped = nullptr;
        bool own = false;
    };
    // Records queued uploads, at most `budget` bytes and at least one that fits `stagingCapacity`; `acquire(bytes)` gives the staging.
    template <typename Acquire, typename Retire>
    auto record(RhiCommandBuffer* cmd, uint64_t budget, uint64_t stagingCapacity, const Acquire& acquire, const Retire& retire) -> void;
    // The upload ring: per frame context, made at the upload budget, grown (on a background job) when the budget is raised or an upload is
    // larger than it.
    auto updateUploadRing() -> void;
    auto updateLargeStaging() -> void;
    // The instance records' staging, for an upload of `bytes` this frame (BufferGrowth, Behind::OwnBuffer).
    auto updateInstanceStaging(uint64_t bytes) -> void;
    auto ensureInstanceCapacity(uint32_t count, uint32_t liveCount, uint64_t frame) -> void;
    auto installInstances(uint32_t capacity, RhiBuffer* buffer, uint32_t count, uint32_t liveCount, uint64_t frame) -> void;

    RhiDevice* device = nullptr;
    DeletionQueue* deletionQueue = nullptr;
    uint64_t currentFrame = 0;
    uint64_t uploadBudget = defaultUploadBudget;
    uint32_t lastUploads = 0;
    uint64_t lastUploadBytes = 0;
    uint64_t lastUploadFrame = 0;
    uint64_t totalUploadBytes = 0;
    bool descriptorsDirty = true;

    // Geometry pool and mesh table
    GrowableBuffer vertices;
    GrowableBuffer positions;
    GrowableBuffer meshlets;
    GrowableBuffer meshletVertices;
    GrowableBuffer meshletTriangles;
    GrowableBuffer meshTable;
    BufferGrowth vertexGrowth{"gpuscene.pool.vertices"}; // the vertex and position buffers together
    BufferGrowth meshletGrowth{"gpuscene.pool.meshlets"};
    BufferGrowth meshletVertexGrowth{"gpuscene.pool.meshletvertices"};
    BufferGrowth meshletTriangleGrowth{"gpuscene.pool.meshlettriangles"};
    BufferGrowth meshTableGrowth{"gpuscene.meshtable", BufferGrowth::Behind::GrowNow};
    PoolAllocator vertexRanges;
    PoolAllocator meshletRanges;
    PoolAllocator meshletVertexRanges;
    PoolAllocator meshletTriangleRanges;
    // Per pool, the capacity a mesh that didn't fit asked for: polled each frame until a growth gives it, then its meshes are placed.
    std::array<uint64_t, 4> poolShort = {};
    uint64_t geometryLimit = 0;
    // Meshes that didn't fit in the pool, in arrival order; placed when removals make room.
    struct WaitingMesh {
        MeshHandle handle;
        std::shared_ptr<const MeshDesc> mesh;
    };
    std::vector<WaitingMesh> waitingMeshes;
    bool poolRoomFreed = false;    // a removal or a growth made room since beginFrame last tried the waiting meshes
    bool poolFullReported = false; // GeometryPoolFull said, GeometryPoolFits not yet
    std::unordered_map<uint32_t, GpuMeshRange> meshes;
    std::unordered_map<uint32_t, std::shared_ptr<const MeshDesc>> meshData; // kept while its uploads are queued

    // Textures and slots
    RhiTexture* fallbackTexture = nullptr;
    RhiTexture* pendingTexture = nullptr;
    std::unordered_map<uint32_t, GpuTextureInfo> gpuTextures;
    std::unordered_map<uint32_t, std::shared_ptr<const TextureDesc>> textureData; // kept while its levels are queued
    std::unordered_map<uint32_t, uint32_t> levelsLeft;                            // by texture: levels not copied yet
    std::vector<uint32_t> texturesCopied;                                         // last level recorded; slots assigned at beginFrame
    std::vector<TextureSlot> slots;
    std::set<uint32_t> freeTextureSlots;
    std::set<uint32_t> waitingTextures;

    // Material table
    GrowableBuffer materialTable;
    BufferGrowth materialTableGrowth{"gpuscene.materials", BufferGrowth::Behind::GrowNow};
    std::unordered_map<uint32_t, MaterialDesc> materialEntries; // by material handle
    std::unordered_map<uint32_t, uint32_t> entryOf;             // material handle to its table entry
    std::set<uint32_t> freeEntries;
    uint32_t entryCount = 1;                                         // entry 0 is "no material"
    std::unordered_map<uint32_t, std::set<uint32_t>> materialsUsing; // texture handle to the materials naming it

    std::deque<Upload> queue;

    // Instance buffer: one GpuInstanceRecord per instance slot, which the task and mesh shaders read at the slot a work item names, then one
    // GpuCullRecord per slot from cullRecordsOffset, which the culling passes read. The access it was left in carries into the next frame's
    // graph so the upload syncs with the previous frame's reads.
    RhiBuffer* instances = nullptr;
    FgAccessFlags instanceAccess = FgAccessFlags::None;
    // Per frame context, CpuToGpu, mapped, kept: the changed records of the slot's frame, packed (updateInstanceStaging). Grown ahead on a
    // background job up to instanceStagingLimit (about 380k records, a large streamed tile); an upload larger than it has (the first at
    // load, a teleport) takes a buffer of its own, made that frame.
    static constexpr uint64_t instanceStagingLimit = 64ull * 1024 * 1024;
    static constexpr uint64_t instanceStagingMinimum = 1024ull * 1024;
    std::vector<GrownBuffer> instanceStaging;
    uint64_t instanceStagingBytes = 0;
    BufferGrowth instanceStagingGrowth{"gpuscene.instances.staging", BufferGrowth::Behind::OwnBuffer};
    uint64_t lastInstanceStagingNeed = 0;
    // Per frame context, CpuToGpu, mapped, kept: the SceneUpload pass's staging (updateUploadRing).
    std::vector<GrownBuffer> uploadRing;
    uint64_t uploadRingBytes = 0;
    BufferGrowth uploadRingGrowth{"gpuscene.upload.staging", BufferGrowth::Behind::Sized};
    // The staging for one upload larger than the ring (a texture level over the budget): made on a background job when that upload is
    // next in the queue, which waits for it, and retired by the frame that copies from it.
    GrownBuffer largeStaging;
    uint64_t largeStagingBytes = 0;
    BufferGrowth largeStagingGrowth{"gpuscene.upload.staging.large", BufferGrowth::Behind::Sized};
    auto largeStagingNeed() const -> uint64_t;
    uint32_t instanceCapacity = 0;
    uint32_t lastInstanceCount = 0; // the slots the last growInstances asked for
    uint32_t generation = 0;
    // The instance buffer's next size, made on a background job once the slots pass render.growth.ahead of its capacity.
    BufferGrowth instanceGrowth{"gpuscene.instances"};
    // The buffer a growth replaced, until the next instance upload copies its contents into the new one on the GPU (the InstanceMove pass):
    // its slots' draw records and culling records (the latter to the new cullRecordsOffset), with the access it was left in.
    RhiBuffer* instanceMoveFrom = nullptr;
    uint32_t instanceMoveSlots = 0;
    FgAccessFlags instanceMoveAccess = FgAccessFlags::None;
    // The slots changed since the last upload, a bit per slot, or every live slot when the buffer holds nothing to keep (its first contents).
    // They wait for a frame that uploads them, which reads them in slot order by scanning the bits: no sort, and a slot changed twice is
    // one bit.
    std::vector<uint64_t> dirtyBits;
    uint64_t dirtyMarked = 0; // bits set
    bool allDirty = false;
    auto markDirty(uint32_t slot) -> void;
    uint32_t lastInstanceUploads = 0; // records and copy regions of the last instance upload
    uint32_t lastInstanceRegions = 0;

    // This frame's import of the instance buffer, whose final access afterExecute keeps; none in a frame without the lit path.
    FgBufferHandle instanceImport;
    bool instanceImported = false;
};
