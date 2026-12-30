#include "renderdebugjson.h"

#include "framegraphdebug.h"

#include <cstdio>
#include <map>
#include <string>

namespace {

auto escape(const std::string& s) -> std::string {
    std::string out;
    out.reserve(s.size() + 2);
    for (char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out += c;
        }
    }
    return out;
}

} // namespace

auto writeRenderDebugJson(FILE* f, const RenderDebugSnapshot& s, const std::function<std::string(uint32_t)>& primPath) -> void {
    const auto& l = s.limits;
    std::fprintf(f, "{\n  \"frame\": %llu,\n", (unsigned long long) s.frameIndex);
    std::fprintf(f, "  \"device\": {\"name\": \"%s\", \"driver\": \"%s\", \"validation\": %s, \"timestamps\": %s, \"calibratedTimestamps\": %s, \"maxPushConstantSize\": %u, \"minUniformBufferOffsetAlignment\": %llu},\n", escape(l.deviceName).c_str(), escape(l.driverName).c_str(), s.validation ? "true" : "false", l.timestamps ? "true" : "false", l.calibratedTimestamps ? "true" : "false", l.maxPushConstantSize, (unsigned long long) l.minUniformBufferOffsetAlignment);
    std::fprintf(f, "  \"swapchain\": {\"width\": %u, \"height\": %u, \"format\": \"%s\", \"images\": %u, \"slot\": %u, \"recreateFailures\": %llu, \"vsync\": %s},\n", s.swapchainExtent.width, s.swapchainExtent.height, toString(s.swapchainFormat), s.swapchainImages, s.currentFrameContext, (unsigned long long) s.swapchainRecreateFailures, s.swapchainVsync ? "true" : "false");
    std::fprintf(f, "  \"exposure\": %.9g, \"exposureSource\": \"cvar\", \"tonemap\": \"%s\",\n", s.exposure, s.toneMap.c_str());
    std::fprintf(f, "  \"specular\": %s,\n", s.specular ? "true" : "false");
    std::fprintf(f, "  \"normalMaps\": %s,\n", s.normalMaps ? "true" : "false");
    std::fprintf(f, "  \"skyReflections\": %s,\n", s.skyReflections ? "true" : "false");
    std::fprintf(f, "  \"inspect\": {\"valid\": %s, \"texture\": %u, \"level\": %u, \"mips\": %u, \"width\": %u, \"height\": %u},\n  \"scene\": {\"instances\": %u, \"culled\": %u, \"materials\": %u, \"materialsWithTexture\": %u, \"cutoutMaterials\": %u, \"cutoutInstances\": %u, \"decalMaterials\": %u, \"decalInstances\": %u, \"lightingMode\": \"%s\", \"lights\": %u, \"shadowLight\": %d, \"cascades\": %u, \"hasSun\": %s, \"sunDirection\": [%.4f, %.4f, %.4f], \"sunRadiance\": [%.4f, %.4f, %.4f], \"shadowMap\": [%u, %u], \"hasSky\": %s, \"skyDrawn\": %s, \"skyMeanRadiance\": [%.4f, %.4f, %.4f]},\n", s.inspect.valid ? "true" : "false", s.inspect.texture, s.inspect.level, s.inspect.mipLevels, s.inspect.levelWidth, s.inspect.levelHeight, s.instanceCount, s.culledInstances, s.materialCount, s.materialsWithTexture, s.cutoutMaterials, s.cutoutInstances, s.decalMaterials, s.decalInstances, s.lightingMode.c_str(), s.lightCount, s.shadowLight, s.cascadeCount, s.hasSun ? "true" : "false", s.sunDirection.x, s.sunDirection.y, s.sunDirection.z, s.sunRadiance.x, s.sunRadiance.y, s.sunRadiance.z, s.shadowMapExtent.width, s.shadowMapExtent.height, s.hasSky ? "true" : "false", s.skyDrawn ? "true" : "false", s.skyMeanRadiance.x, s.skyMeanRadiance.y, s.skyMeanRadiance.z);

    std::fprintf(f, "  \"meshes\": [\n");
    for (size_t i = 0; i < s.meshes.size(); i++) {
        const auto& m = s.meshes[i];
        std::fprintf(f, "    {\"mesh\": %u, \"triangles\": %u, \"vertices\": %u, \"meshlets\": %u, \"vertexBytes\": %llu, \"meshletBytes\": %llu, \"instances\": %u}%s\n", m.meshIndex, m.triangleCount, m.vertexCount, m.meshletCount, (unsigned long long) m.vertexBytes, (unsigned long long) m.meshletBytes, m.instances, i + 1 < s.meshes.size() ? "," : "");
    }
    std::fprintf(f, "  ],\n  \"textures\": [\n");
    for (size_t i = 0; i < s.textures.size(); i++) {
        const auto& t = s.textures[i];
        auto firstSlot = t.bindings.empty() ? 0u : t.bindings.front().slot;
        std::fprintf(f, "    {\"texture\": %u, \"slot\": %u, \"materials\": %zu, \"width\": %u, \"height\": %u, \"mips\": %u, \"format\": \"%s\", \"form\": \"%s\", \"bytes\": %llu, \"bindings\": [", t.textureIndex, firstSlot, t.materials.size(), t.width, t.height, t.mipLevels, toString(t.format), t.form.c_str(), (unsigned long long) t.bytes);
        for (size_t j = 0; j < t.bindings.size(); j++) {
            const auto& binding = t.bindings[j];
            std::fprintf(f, "%s{\"slot\": %u, \"users\": %u, \"wrapS\": \"%s\", \"wrapT\": \"%s\"}", j == 0 ? "" : ", ", binding.slot, binding.users, binding.wrapS, binding.wrapT);
        }
        std::fprintf(f, "]}%s\n", i + 1 < s.textures.size() ? "," : "");
    }
    std::fprintf(f, "  ],\n  \"passes\": [\n");
    for (size_t i = 0; i < s.passes.size(); i++) {
        const auto& p = s.passes[i];
        std::fprintf(f, "    {\"name\": \"%s\", \"culled\": %s, \"gpuMs\": %.4f, \"draws\": %u, \"dispatches\": %u, \"barriers\": %u, \"pipelineBinds\": %u, \"descriptorBinds\": %u, \"bufferBinds\": %u, \"indirectDraws\": %u, \"copies\": %u, \"primitives\": %llu}%s\n", escape(p.name).c_str(), p.culled ? "true" : "false", p.gpuTimeMs, p.stats.draws, p.stats.dispatches, p.stats.barriers, p.stats.pipelineBinds, p.stats.descriptorBinds, p.stats.bufferBinds, p.stats.indirectDraws, p.stats.copies, (unsigned long long) p.stats.primitives, i + 1 < s.passes.size() ? "," : "");
    }
    std::fprintf(f, "  ],\n  \"frameTotals\": {\"draws\": %u, \"dispatches\": %u, \"barriers\": %u, \"primitives\": %llu},\n", s.frameTotals.draws, s.frameTotals.dispatches, s.frameTotals.barriers, (unsigned long long) s.frameTotals.primitives);
    std::fprintf(f, "  \"pool\": {\"allocationsTotal\": %u, \"textures\": [\n", s.poolAllocationsTotal);
    for (size_t i = 0; i < s.poolTextures.size(); i++) {
        const auto& t = s.poolTextures[i];
        std::fprintf(f, "    {\"width\": %u, \"height\": %u, \"format\": \"%s\", \"inUse\": %s}%s\n", t.width, t.height, toString(t.format), t.inUse ? "true" : "false", i + 1 < s.poolTextures.size() ? "," : "");
    }
    std::fprintf(f, "  ]},\n  \"draws\": [\n");
    for (size_t i = 0; i < s.draws.size(); i++) {
        const auto& d = s.draws[i];
        std::fprintf(f, "    {\"pass\": \"%s\", \"index\": %u, \"prim\": \"%s\", \"instance\": %u, \"mesh\": %u, \"material\": %u, \"indexOffset\": %u, \"indexCount\": %u, \"meshlets\": %u}%s\n", escape(d.pass).c_str(), d.drawIndex, escape(primPath(d.prim)).c_str(), d.instance, d.mesh, d.material, d.indexOffset, d.indexCount, d.meshlets, i + 1 < s.draws.size() ? "," : "");
    }
    std::fprintf(f, "  ]\n}\n");
}

auto writeRenderDebugJson(const char* path, const RenderDebugSnapshot& s, const std::function<std::string(uint32_t)>& primPath) -> bool {
    auto* f = std::fopen(path, "w");
    if (f == nullptr) {
        return false;
    }
    writeRenderDebugJson(f, s, primPath);
    std::fclose(f);
    return true;
}

auto writeMemoryJson(FILE* f, const RenderDebugSnapshot& s) -> void {
    std::fprintf(f, "{\n  \"frame\": %llu,\n  \"heaps\": [\n", (unsigned long long) s.frameIndex);
    for (size_t i = 0; i < s.heaps.size(); i++) {
        const auto& h = s.heaps[i];
        std::fprintf(f, "    {\"heap\": %zu, \"deviceLocal\": %s, \"size\": %llu, \"budget\": %llu, \"usage\": %llu, \"allocated\": %llu}%s\n", i, h.deviceLocal ? "true" : "false", (unsigned long long) h.size, (unsigned long long) h.budget, (unsigned long long) h.usage, (unsigned long long) h.allocated, i + 1 < s.heaps.size() ? "," : "");
    }
    // Category: the name up to the first '.' or ':'.
    std::map<std::string, std::pair<uint64_t, uint32_t>> categories;
    uint64_t total = 0;
    for (const auto& a : s.allocations) {
        auto category = a.name.empty() ? std::string("(unnamed)") : a.name.substr(0, a.name.find_first_of(".:"));
        categories[category].first += a.bytes;
        categories[category].second++;
        total += a.bytes;
    }
    const auto& pool = s.geometryPool;
    std::fprintf(f,
                 "  ],\n  \"geometryPool\": {\"limitBytes\": %llu, \"vertices\": {\"limit\": %llu, \"capacity\": %llu, \"used\": %llu}, \"meshlets\": {\"limit\": %llu, \"capacity\": %llu, \"used\": %llu}, \"meshletVertices\": {\"limit\": %llu, \"capacity\": %llu, \"used\": %llu}, \"meshletTriangles\": {\"limit\": %llu, \"capacity\": %llu, \"used\": %llu}, \"waitingMeshes\": %u, \"waitingBytes\": %llu},\n  \"totalBytes\": %llu,\n  \"categories\": [\n",
                 (unsigned long long) pool.limitBytes,
                 (unsigned long long) pool.vertices.limit,
                 (unsigned long long) pool.vertices.capacity,
                 (unsigned long long) pool.vertices.used,
                 (unsigned long long) pool.meshlets.limit,
                 (unsigned long long) pool.meshlets.capacity,
                 (unsigned long long) pool.meshlets.used,
                 (unsigned long long) pool.meshletVertices.limit,
                 (unsigned long long) pool.meshletVertices.capacity,
                 (unsigned long long) pool.meshletVertices.used,
                 (unsigned long long) pool.meshletTriangles.limit,
                 (unsigned long long) pool.meshletTriangles.capacity,
                 (unsigned long long) pool.meshletTriangles.used,
                 pool.waitingMeshes,
                 (unsigned long long) pool.waitingBytes,
                 (unsigned long long) total);
    size_t index = 0;
    for (const auto& [name, value] : categories) {
        std::fprintf(f, "    {\"category\": \"%s\", \"allocations\": %u, \"bytes\": %llu}%s\n", escape(name).c_str(), value.second, (unsigned long long) value.first, ++index < categories.size() ? "," : "");
    }
    std::fprintf(f, "  ],\n  \"allocations\": [\n");
    for (size_t i = 0; i < s.allocations.size(); i++) {
        const auto& a = s.allocations[i];
        std::fprintf(f, "    {\"sequence\": %llu, \"name\": \"%s\", \"kind\": \"%s\", \"memory\": \"%s\", \"bytes\": %llu, \"requested\": %llu, \"heap\": %u, \"usageBits\": %u", (unsigned long long) a.sequence, escape(a.name).c_str(), a.kind == RhiAllocationInfo::Kind::Buffer ? "buffer" : "texture", rhiMemoryUsageName(a.memory), (unsigned long long) a.bytes, (unsigned long long) a.requested, a.heap, a.usageBits);
        if (a.kind == RhiAllocationInfo::Kind::Texture) {
            std::fprintf(f, ", \"width\": %u, \"height\": %u, \"mips\": %u, \"layers\": %u, \"format\": \"%s\"", a.width, a.height, a.mipLevels, a.arrayLayers, toString(a.format));
        }
        std::fprintf(f, "}%s\n", i + 1 < s.allocations.size() ? "," : "");
    }
    std::fprintf(f, "  ]\n}\n");
}

auto writeMemoryJson(const char* path, const RenderDebugSnapshot& s) -> bool {
    auto* f = std::fopen(path, "w");
    if (f == nullptr) {
        return false;
    }
    writeMemoryJson(f, s);
    std::fclose(f);
    return true;
}
