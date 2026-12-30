#include "renderdebugwindow.h"
#include "uistyle.h"

#include "framegraphdebug.h"
#include "lightingpass.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

auto formatBytes(uint64_t bytes, char* out, size_t size) -> const char* {
    if (bytes >= 1024ull * 1024ull * 1024ull) {
        std::snprintf(out, size, "%.2f GiB", (double) bytes / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ull * 1024ull) {
        std::snprintf(out, size, "%.2f MiB", (double) bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ull) {
        std::snprintf(out, size, "%.1f KiB", (double) bytes / 1024.0);
    } else {
        std::snprintf(out, size, "%llu B", (unsigned long long) bytes);
    }
    return out;
}

auto drawTextureInspector(const RenderDebugSnapshot& s, const PrimPathOf& primPath, RenderDebugDrawState& drawState) -> void {
    auto& req = drawState.inspect;
    if (!req.enabled) {
        return;
    }
    ImGui::Separator();
    ImGui::Text("Texture inspector: texture %u", req.texture);
    ImGui::SameLine();
    if (ImGui::SmallButton("Close")) {
        req.enabled = false;
        drawState.inspectChanged = true;
        return;
    }
    const auto& insp = s.inspect;
    if (!insp.valid || insp.texture != req.texture) {
        ImGui::TextDisabled("(waiting for the render thread)");
        return;
    }
    int level = (int) req.level;
    ImGui::SetNextItemWidth(200.0f);
    if (uistyle::sliderInt("Level", &level, 0, (int) insp.mipLevels - 1)) {
        req.level = (uint32_t) level;
        drawState.inspectChanged = true;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Dump level")) {
        drawState.dumpRequested = true;
    }
    char buf[32];
    ImGui::Text("%ux%u, %s, %u levels", insp.levelWidth, insp.levelHeight, formatBytes(insp.levelBytes, buf, sizeof(buf)), insp.mipLevels);
    if (insp.previewTextureId != 0) {
        ImGui::Image((ImTextureID) insp.previewTextureId, ImVec2((float) insp.previewWidth, (float) insp.previewHeight));
    }
    // Who binds it: unique prims from the draw log, through the materials naming the texture.
    ImGui::TextUnformatted("Bound by");
    std::vector<uint32_t> materials;
    for (const auto& t : s.textures) {
        if (t.textureIndex == req.texture) {
            for (const auto& binding : t.bindings) {
                ImGui::Text("Slot %u: S %s, T %s (%u uses)", binding.slot, binding.wrapS, binding.wrapT, binding.users);
            }
            materials = t.materials;
        }
    }
    std::vector<uint32_t> prims;
    for (const auto& d : s.draws) {
        bool binds = std::find(materials.begin(), materials.end(), d.material) != materials.end();
        if (binds && d.prim != 0 && std::find(prims.begin(), prims.end(), d.prim) == prims.end()) {
            prims.push_back(d.prim);
        }
    }
    if (prims.empty()) {
        ImGui::TextDisabled("(no draws logged this frame)");
    }
    for (auto prim : prims) {
        auto path = primPath(prim);
        ImGui::BulletText("%s", !path.empty() ? path.c_str() : "(unknown prim)");
    }
}

auto drawSceneTab(const RenderDebugSnapshot& s, const PrimPathOf& primPath, RenderDebugDrawState& drawState) -> void {
    uint64_t triangles = 0;
    uint64_t vertices = 0;
    uint64_t meshBytes = 0;
    for (const auto& m : s.meshes) {
        triangles += m.triangleCount;
        vertices += m.vertexCount;
        meshBytes += m.vertexBytes + m.meshletBytes;
    }
    uint64_t textureBytes = 0;
    for (const auto& t : s.textures) {
        textureBytes += t.bytes;
    }
    char buf[32];
    char buf2[32];
    ImGui::Text("%u instances (%u culled), %zu meshes, %llu triangles, %llu vertices, %s", s.instanceCount, s.culledInstances, s.meshes.size(), (unsigned long long) triangles, (unsigned long long) vertices, formatBytes(meshBytes, buf, sizeof(buf)));
    ImGui::Text("%u materials, %u with a texture, %u cutout (%u instances), %u decal (%u instances), %zu textures, %s", s.materialCount, s.materialsWithTexture, s.cutoutMaterials, s.cutoutInstances, s.decalMaterials, s.decalInstances, s.textures.size(), formatBytes(textureBytes, buf2, sizeof(buf2)));
    ImGui::Text("Lighting: %s (the Lights window has every light)", s.lightingMode.c_str());
    if (s.hasSun) {
        ImGui::Text("%u direct lights; sun direction (%.2f %.2f %.2f) radiance (%.2f %.2f %.2f) shadow colour (%.2f %.2f %.2f); shadow map %ux%u", s.lightCount, s.sunDirection.x, s.sunDirection.y, s.sunDirection.z, s.sunRadiance.x, s.sunRadiance.y, s.sunRadiance.z, s.sunShadowColor.x, s.sunShadowColor.y, s.sunShadowColor.z, s.shadowMapExtent.width, s.shadowMapExtent.height);
    } else {
        ImGui::Text("%u direct lights, none of them distant: no sun, no shadow cascades", s.lightCount);
    }
    if (s.hasSky) {
        ImGui::Text("Sky reflections: %s (%u x %u, %u levels)", s.skyReflections ? "on" : "off", s.reflectionWidth, s.reflectionHeight, s.reflectionLevels);
        ImGui::Text("Sky: the dome light's image, %s; mean radiance (%.3f %.3f %.3f) (the environment record has its light up and down)", s.skyDrawn ? "drawn and lighting" : "not drawn (loading, render.sky.on off, or preview lighting)", s.skyMeanRadiance.x, s.skyMeanRadiance.y, s.skyMeanRadiance.z);
    } else {
        ImGui::Text("Sky: none (no dome light): the clear colour, and no light from a dome");
    }
    ImGui::Separator();

    // Meshes, sortable.
    ImGui::TextUnformatted("Meshes");
    if (ImGui::BeginTable("##meshes", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Sortable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0, 220.0f))) {
        ImGui::TableSetupColumn("Mesh", ImGuiTableColumnFlags_WidthFixed, 60.0f);
        ImGui::TableSetupColumn("Triangles", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Vertices");
        ImGui::TableSetupColumn("Meshlets");
        ImGui::TableSetupColumn("Vertex bytes");
        ImGui::TableSetupColumn("Meshlet bytes");
        ImGui::TableSetupColumn("Instances");
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();

        std::vector<const RenderDebugMesh*> rows;
        rows.reserve(s.meshes.size());
        for (const auto& m : s.meshes) {
            rows.push_back(&m);
        }
        if (auto* sort = ImGui::TableGetSortSpecs(); sort != nullptr && sort->SpecsCount > 0) {
            auto spec = sort->Specs[0];
            auto asc = spec.SortDirection == ImGuiSortDirection_Ascending;
            std::sort(rows.begin(), rows.end(), [&](const RenderDebugMesh* a, const RenderDebugMesh* b) {
                auto key = [&](const RenderDebugMesh* m) -> uint64_t {
                    switch (spec.ColumnIndex) {
                        case 0:
                            return m->meshIndex;
                        case 1:
                            return m->triangleCount;
                        case 2:
                            return m->vertexCount;
                        case 3:
                            return m->meshletCount;
                        case 4:
                            return m->vertexBytes;
                        case 5:
                            return m->meshletBytes;
                        default:
                            return m->instances;
                    }
                };
                return asc ? key(a) < key(b) : key(a) > key(b);
            });
        }
        for (const auto* m : rows) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%u", m->meshIndex);
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%u", m->triangleCount);
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%u", m->vertexCount);
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%u", m->meshletCount);
            ImGui::TableSetColumnIndex(4);
            ImGui::TextUnformatted(formatBytes(m->vertexBytes, buf, sizeof(buf)));
            ImGui::TableSetColumnIndex(5);
            ImGui::TextUnformatted(formatBytes(m->meshletBytes, buf, sizeof(buf)));
            ImGui::TableSetColumnIndex(6);
            ImGui::Text("%u", m->instances);
        }
        ImGui::EndTable();
    }

    ImGui::TextUnformatted("Textures");
    if (ImGui::BeginTable("##textures", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0, 180.0f))) {
        ImGui::TableSetupColumn("Texture", ImGuiTableColumnFlags_WidthFixed, 70.0f);
        ImGui::TableSetupColumn("Size");
        ImGui::TableSetupColumn("Format");
        ImGui::TableSetupColumn("Mips");
        ImGui::TableSetupColumn("Bytes");
        ImGui::TableSetupColumn("Form");
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        for (const auto& t : s.textures) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::PushID((int) t.textureIndex);
            char label[32];
            std::snprintf(label, sizeof(label), "%u", t.textureIndex);
            bool selected = drawState.inspect.enabled && drawState.inspect.texture == t.textureIndex;
            if (ImGui::Selectable(label, selected, ImGuiSelectableFlags_SpanAllColumns)) {
                drawState.inspect = {.enabled = true, .texture = t.textureIndex, .level = 0};
                drawState.inspectChanged = true;
            }
            ImGui::PopID();
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%ux%u", t.width, t.height);
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(toString(t.format));
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%u", t.mipLevels);
            ImGui::TableSetColumnIndex(4);
            ImGui::TextUnformatted(formatBytes(t.bytes, buf, sizeof(buf)));
            ImGui::TableSetColumnIndex(5);
            ImGui::TextUnformatted(t.form.c_str());
        }
        ImGui::EndTable();
    }
    drawTextureInspector(s, primPath, drawState);
}

auto drawDrawList(const RenderDebugSnapshot& s, const PrimPathOf& primPath, uint32_t& selectedPrim, RenderDebugDrawState& drawState) -> void {
    ImGui::Separator();
    ImGui::Text("Draws (%zu logged)", s.draws.size());

    // One collapsible table per pass with draws.
    const char* currentPass = nullptr;
    bool open = false;
    for (size_t i = 0; i < s.draws.size(); i++) {
        const auto& d = s.draws[i];
        if (currentPass == nullptr || std::strcmp(currentPass, d.pass) != 0) {
            if (open) {
                ImGui::EndTable();
                ImGui::TreePop();
            }
            currentPass = d.pass;
            uint32_t passDraws = 0;
            for (size_t j = i; j < s.draws.size() && std::strcmp(s.draws[j].pass, d.pass) == 0; j++) {
                passDraws++;
            }
            char label[96];
            std::snprintf(label, sizeof(label), "%s: %u draws###%s", d.pass, passDraws, d.pass);
            open = ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_SpanAvailWidth);
            if (open) {
                open = ImGui::BeginTable("##draws", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0, 240.0f));
                if (open) {
                    ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 40.0f);
                    ImGui::TableSetupColumn("Prim");
                    ImGui::TableSetupColumn("Mesh", ImGuiTableColumnFlags_WidthFixed, 50.0f);
                    ImGui::TableSetupColumn("Material", ImGuiTableColumnFlags_WidthFixed, 60.0f);
                    ImGui::TableSetupColumn("Triangles", ImGuiTableColumnFlags_WidthFixed, 80.0f);
                    ImGui::TableSetupColumn("Index range", ImGuiTableColumnFlags_WidthFixed, 130.0f);
                    ImGui::TableSetupScrollFreeze(0, 1);
                    ImGui::TableHeadersRow();
                } else {
                    ImGui::TreePop();
                }
            }
        }
        if (!open) {
            continue;
        }
        ImGui::TableNextRow();
        ImGui::PushID((int) i);
        ImGui::TableSetColumnIndex(0);
        ImGui::Text("%u", d.drawIndex);
        ImGui::TableSetColumnIndex(1);
        auto path = primPath(d.prim);
        bool selected = selectedPrim == d.prim && d.prim != 0;
        if (ImGui::Selectable(!path.empty() ? path.c_str() : "(unknown prim)", selected, ImGuiSelectableFlags_SpanAllColumns)) {
            selectedPrim = d.prim;
        }
        ImGui::TableSetColumnIndex(2);
        ImGui::Text("%u", d.mesh);
        ImGui::TableSetColumnIndex(3);
        ImGui::Text("%u", d.material);
        ImGui::TableSetColumnIndex(4);
        ImGui::Text("%u", d.indexCount / 3);
        ImGui::TableSetColumnIndex(5);
        ImGui::Text("%u .. %u", d.indexOffset, d.indexOffset + d.indexCount);
        ImGui::PopID();
    }
    if (open) {
        ImGui::EndTable();
        ImGui::TreePop();
    }
}

auto drawFrameTab(const RenderDebugSnapshot& s) -> void {
    const auto& t = s.frameTotals;
    ImGui::Text("Frame #%llu: %u draws, %u dispatches, %u barriers, %u pipeline binds, %u descriptor binds, %u copies, %llu primitives", (unsigned long long) s.frameIndex, t.draws, t.dispatches, t.barriers, t.pipelineBinds, t.descriptorBinds, t.copies, (unsigned long long) t.primitives);
    ImGui::Text("Swapchain %ux%u %s, %u images, slot %u, %s", s.swapchainExtent.width, s.swapchainExtent.height, toString(s.swapchainFormat), s.swapchainImages, s.currentFrameContext, s.swapchainVsync ? "vsync" : "no vsync");
    if (s.swapchainRecreateFailures > 0) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "recreate failing (%llu tries)", (unsigned long long) s.swapchainRecreateFailures);
    }
    ImGui::Separator();

    if (ImGui::BeginTable("##passes", 8, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Pass");
        ImGui::TableSetupColumn("GPU ms", ImGuiTableColumnFlags_WidthFixed, 64.0f);
        ImGui::TableSetupColumn("Draws", ImGuiTableColumnFlags_WidthFixed, 56.0f);
        ImGui::TableSetupColumn("Dispatches", ImGuiTableColumnFlags_WidthFixed, 74.0f);
        ImGui::TableSetupColumn("Primitives", ImGuiTableColumnFlags_WidthFixed, 90.0f);
        ImGui::TableSetupColumn("Barriers", ImGuiTableColumnFlags_WidthFixed, 64.0f);
        ImGui::TableSetupColumn("Binds", ImGuiTableColumnFlags_WidthFixed, 56.0f);
        ImGui::TableSetupColumn("Copies", ImGuiTableColumnFlags_WidthFixed, 56.0f);
        ImGui::TableHeadersRow();
        for (const auto& p : s.passes) {
            ImGui::TableNextRow();
            if (p.culled) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            }
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(p.name.c_str());
            ImGui::TableSetColumnIndex(1);
            if (p.gpuTimeMs >= 0.0) {
                ImGui::Text("%.3f", p.gpuTimeMs);
            } else {
                ImGui::TextDisabled("-");
            }
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%u", p.stats.draws);
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%u", p.stats.dispatches);
            ImGui::TableSetColumnIndex(4);
            ImGui::Text("%llu", (unsigned long long) p.stats.primitives);
            ImGui::TableSetColumnIndex(5);
            ImGui::Text("%u", p.stats.barriers);
            ImGui::TableSetColumnIndex(6);
            ImGui::Text("%u", p.stats.pipelineBinds + p.stats.descriptorBinds);
            ImGui::TableSetColumnIndex(7);
            ImGui::Text("%u", p.stats.copies);
            if (p.culled) {
                ImGui::PopStyleColor();
            }
        }
        ImGui::EndTable();
    }

    ImGui::Separator();
    ImGui::Text("Transient pool: %zu textures, %u allocations since start", s.poolTextures.size(), s.poolAllocationsTotal);
    if (ImGui::BeginTable("##pool", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Size");
        ImGui::TableSetupColumn("Format");
        ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 80.0f);
        ImGui::TableHeadersRow();
        for (const auto& t : s.poolTextures) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%ux%u", t.width, t.height);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(toString(t.format));
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(t.inUse ? "in use" : "available");
        }
        ImGui::EndTable();
    }
}

auto drawViewTab(RenderDebugViewFlags& view) -> void {
    if (uistyle::beginProperties("##view")) {
        uistyle::property("View mode", "What the viewport shows: the lit image, or one of the debug views.");
        ImGui::Combo("##viewmode", &view.viewMode, viewModeLabels.data(), (int) viewModeLabels.size());
        uistyle::endProperties();
    }

    ImGui::SeparatorText("Overlays");
    if (uistyle::beginProperties("##overlays")) {
        uistyle::property("Buffer overlay");
        uistyle::checkbox("##bufferoverlay", &view.showBufferOverlay);
        uistyle::property("Shadow overlay");
        uistyle::checkbox("##shadowoverlay", &view.showShadowOverlay);
        uistyle::property("Anti-aliasing (FXAA)");
        uistyle::checkbox("##fxaa", &view.antiAliasing);
        uistyle::property("Grid");
        uistyle::checkbox("##grid", &view.showGrid);
        uistyle::property("Origin");
        uistyle::checkbox("##origin", &view.showOrigin);
        uistyle::property("Gizmos");
        uistyle::checkbox("##gizmos", &view.showGizmo);
        uistyle::property("AABBs");
        uistyle::checkbox("##aabbs", &view.showAABBs);
        uistyle::property("Light gizmos");
        uistyle::checkbox("##lightgizmos", &view.showLightGizmos);
        uistyle::endProperties();
    }

    ImGui::SeparatorText("Shadows");
    if (uistyle::beginProperties("##shadows")) {
        int cascades = (int) view.shadow.count;
        uistyle::property("Cascades");
        if (uistyle::sliderInt("##cascades", &cascades, 1, (int) maxShadowCascades)) {
            view.shadow.count = (uint32_t) cascades;
        }
        static const uint32_t tileSizes[] = {512, 1024, 2048};
        static const char* tileNames[] = {"512", "1024", "2048"};
        int tileIndex = 1;
        for (int i = 0; i < 3; i++) {
            if (view.shadow.tileSize == tileSizes[i]) {
                tileIndex = i;
            }
        }
        uistyle::property("Tile size");
        if (ImGui::Combo("##tilesize", &tileIndex, tileNames, 3)) {
            view.shadow.tileSize = tileSizes[tileIndex];
        }
        uistyle::property("Split lambda");
        uistyle::sliderFloat("##splitlambda", &view.shadow.splitLambda, 0.0f, 1.0f, "%.2f");
        uistyle::property("Distance (m)");
        uistyle::sliderFloat("##shadowdistance", &view.shadow.maxDistance, 10.0f, 5000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
        uistyle::property("PCF", "Hardware depth compare over 3x3 texels.");
        uistyle::checkbox("##pcf", &view.shadow.pcf);
        uistyle::endProperties();
    }

    ImGui::Checkbox("Decals", &view.decals);
    ImGui::Checkbox("GGX sunlight and normalized diffuse", &view.specular);
    ImGui::BeginDisabled(!view.specular);
    ImGui::Checkbox("Normal maps", &view.normalMaps);
    ImGui::EndDisabled();
    ImGui::SeparatorText("Tone mapping");
    ImGui::TextDisabled("Lighting pass before FXAA. Diagnostic views bypass tone mapping.");
    if (uistyle::beginProperties("##display")) {
        uistyle::property("Operator");
        ImGui::Combo("##tonemap", &view.toneMap, toneMapLabels.data(), (int) toneMapLabels.size());
        uistyle::property("Exposure (stops)");
        uistyle::sliderFloat("##exposure", &view.exposure, -16.0f, 16.0f, "%.2f");
        uistyle::endProperties();
    }
    std::array<float, 129> curve;
    for (size_t i = 0; i < curve.size(); i++) {
        float grey = 0.18f * std::exp2(view.exposure + (float) i / 8.0f - 8.0f);
        if (view.toneMap == (int) ToneMap::Neutral) {
            grey = grey < 0.08f ? 6.25f * grey * grey : grey - 0.04f;
            if (grey >= 0.76f) {
                grey = 1.0f - 0.24f * 0.24f / (grey - 0.52f);
            }
        }
        curve[i] = std::min(grey, 1.0f);
    }
    ImGui::PlotLines("##response", curve.data(), (int) curve.size(), 0, "Grey response: -8 to +8 stops", 0.0f, 1.0f, ImVec2(-1.0f, 80.0f));
    ImGui::TextDisabled("Exposure view: blue below middle grey, green at middle grey, red above it.");
    if (ImGui::SmallButton("Reset tone mapping")) {
        view.exposure = 0.0f;
        view.toneMap = (int) ToneMap::Neutral;
    }
    ImGui::SeparatorText("Preview fill");
    ImGui::TextDisabled("Preview lighting only: sky colour on faces turned up, ground colour on faces turned down, as fractions of the preview sun.");
    if (uistyle::beginProperties("##ambient")) {
        uistyle::property("Sky");
        ImGui::ColorEdit3("##sky", &view.ambient.sky.x, ImGuiColorEditFlags_Float);
        uistyle::property("Ground");
        ImGui::ColorEdit3("##ground", &view.ambient.ground.x, ImGuiColorEditFlags_Float);
        uistyle::endProperties();
    }
    if (ImGui::SmallButton("Reset ambient")) {
        view.ambient = AmbientSettings{};
    }

    ImGui::SeparatorText("Texture sampling");
    if (uistyle::beginProperties("##sampling")) {
        static const float anisoSteps[] = {0.0f, 2.0f, 4.0f, 8.0f, 16.0f};
        int anisoIndex = 0;
        for (int i = 0; i < 5; i++) {
            if (view.sampler.maxAnisotropy >= anisoSteps[i]) {
                anisoIndex = i;
            }
        }
        static const char* anisoNames[] = {"off", "2x", "4x", "8x", "16x"};
        const char* samplerTip = "Material sampler. Min LOD forces coarser levels; the Mip level view shows what the sampler picks.";
        uistyle::property("Anisotropy", samplerTip);
        if (ImGui::Combo("##anisotropy", &anisoIndex, anisoNames, 5)) {
            view.sampler.maxAnisotropy = anisoSteps[anisoIndex];
        }
        uistyle::property("LOD bias", samplerTip);
        uistyle::sliderFloat("##lodbias", &view.sampler.lodBias, -2.0f, 4.0f, "%.2f");
        uistyle::property("Min LOD", samplerTip);
        uistyle::sliderFloat("##minlod", &view.sampler.minLod, 0.0f, 12.0f, "%.0f");
        uistyle::property("Nearest mip", samplerTip);
        uistyle::checkbox("##nearestmip", &view.sampler.nearestMip);
        uistyle::endProperties();
    }
}

auto drawDeviceTab(const RenderDebugSnapshot& s) -> void {
    const auto& l = s.limits;
    ImGui::Text("%s", l.deviceName);
    ImGui::Text("Driver: %s", l.driverName);
    ImGui::Text("Validation: %s", s.validation ? "on" : "off");
    ImGui::Separator();
    ImGui::Text("Uniform buffer offset alignment: %llu", (unsigned long long) l.minUniformBufferOffsetAlignment);
    ImGui::Text("Max push constant size: %u", l.maxPushConstantSize);
    ImGui::Text("Wide lines: %s (max %.1f)", l.wideLines ? "yes" : "no", l.maxLineWidth);
    ImGui::Text("Sampler anisotropy: %s", l.samplerAnisotropy ? "yes" : "no");
    ImGui::Text("Timestamps: %s, %.3f ns per tick, calibrated: %s", l.timestamps ? "yes" : "no", l.timestampPeriodNs, l.calibratedTimestamps ? "yes" : "no");
}

} // namespace

auto pipelineStateName(PipelineState state) -> const char* {
    switch (state) {
        case PipelineState::Pending:
            return "pending";
        case PipelineState::Ready:
            return "ready";
        case PipelineState::Failed:
            return "failed";
    }
    return "pending";
}

// Every pipeline the passes registered: when it is created (start-up or first use), its state, and its shaders with their hashes.
auto drawPipelinesTab(const RenderDebugSnapshot& s) -> void {
    ImGui::Text("%zu pipelines", s.pipelines.size());
    if (!ImGui::BeginTable("##pipelines", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0, 360.0f))) {
        return;
    }
    ImGui::TableSetupColumn("Pipeline");
    ImGui::TableSetupColumn("Use", ImGuiTableColumnFlags_WidthFixed, 70.0f);
    ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 60.0f);
    ImGui::TableSetupColumn("Shaders");
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    for (const auto& p : s.pipelines) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(p.name.c_str());
        ImGui::TableSetColumnIndex(1);
        ImGui::TextUnformatted(p.use == PipelineUse::AtStart ? "at start" : "first use");
        ImGui::TableSetColumnIndex(2);
        ImGui::TextUnformatted(pipelineStateName(p.state));
        ImGui::TableSetColumnIndex(3);
        for (const auto& [id, hash] : p.shaders) {
            ImGui::Text("%s %s", id.c_str(), hash.empty() ? "(not arrived)" : hash.c_str());
        }
        if (!p.error.empty()) {
            ImGui::TextWrapped("%s", p.error.c_str());
        }
    }
    ImGui::EndTable();
}

auto drawRenderDebugWindow(bool& show, const std::optional<RenderDebugSnapshot>& snap, RenderDebugViewFlags& view, const PrimPathOf& primPath, uint32_t& selectedPrim, RenderDebugDrawState& drawState) -> bool {
    bool screenshot = false;
    if (!show) {
        return false;
    }
    ImGui::SetNextWindowSize(ImVec2(820, 560), ImGuiCond_FirstUseEver);
    if (!uistyle::beginWindow("Render Debug", &show)) {
        ImGui::End();
        return false;
    }
    if (ImGui::BeginTabBar("##rd_tabs", ImGuiTabBarFlags_DrawSelectedOverline)) {
        if (ImGui::BeginTabItem("Scene")) {
            uistyle::beginPanel("##scenepanel");
            if (snap.has_value()) {
                drawSceneTab(*snap, primPath, drawState);
            } else {
                ImGui::TextDisabled("Waiting for render thread snapshot...");
            }
            uistyle::endPanel();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Frame")) {
            uistyle::beginPanel("##framepanel");
            if (snap.has_value()) {
                drawFrameTab(*snap);
                drawDrawList(*snap, primPath, selectedPrim, drawState);
            } else {
                ImGui::TextDisabled("Waiting for render thread snapshot...");
            }
            uistyle::endPanel();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("View")) {
            uistyle::beginPanel("##viewpanel");
            drawViewTab(view);
            ImGui::Separator();
            if (ImGui::Button("Screenshot (F12)")) {
                screenshot = true;
            }
            ImGui::SameLine();
            ImGui::TextDisabled("writes screenshot_<frame>.png in the working directory");
            uistyle::endPanel();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Pipelines")) {
            uistyle::beginPanel("##pipelinespanel");
            if (snap.has_value()) {
                drawPipelinesTab(*snap);
            } else {
                ImGui::TextDisabled("Waiting for render thread snapshot...");
            }
            uistyle::endPanel();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Device")) {
            uistyle::beginPanel("##devicepanel");
            if (snap.has_value()) {
                drawDeviceTab(*snap);
            } else {
                ImGui::TextDisabled("Waiting for render thread snapshot...");
            }
            uistyle::endPanel();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
    return screenshot;
}
