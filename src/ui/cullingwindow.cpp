#include "cullingwindow.h"
#include "uistyle.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdint>
#include <imgui.h>

namespace {

auto helpMarker(const char* text) -> void {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", text);
    }
}

auto percentOf(uint64_t part, uint64_t whole) -> float {
    return whole > 0 ? 100.0f * (float) part / (float) whole : 0.0f;
}

} // namespace

void drawCullingWindow(bool& show, CullingWindowInputs in) {
    if (!show) {
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(760, 560), ImGuiCond_FirstUseEver);
    if (!uistyle::beginWindow("Culling", &show)) {
        ImGui::End();
        return;
    }
    uistyle::beginPanel("##culling");
    const auto& cull = in.cull;

    if (uistyle::beginProperties("##switches")) {
        uistyle::property("Frustum culling");
        uistyle::checkbox("##frustum", &in.enabled);
        uistyle::property("Freeze frustum", "Keeps culling against the camera pose at the moment of freezing while the view moves on.\nThe frozen frustum is drawn in yellow.");
        uistyle::checkbox("##freeze", &in.frozen);
        uistyle::property("Occlusion culling",
                          "Two phases: what was visible last frame is drawn, a depth pyramid is built from its depth, and everything else\n"
                          "is tested against it and drawn if it shows. By default the geometry pass draws both phases; with the depth\n"
                          "prepass on, the prepass does, and the geometry pass tests every meshlet against a pyramid of its whole depth.\n"
                          "While the culling camera isn't the rendered one, the phases draw from it into a depth of their own.\n"
                          "Off while culling is off.");
        uistyle::checkbox("##occlusion", &in.occlusion);
        uistyle::property("Show culled", "Every instance AABB: green drawn, red culled (frustum or occlusion) in the overlay view.");
        uistyle::checkbox("##showculled", &in.showCulled);

        const char* views[] = {"camera", "cascade 0", "cascade 1", "cascade 2", "cascade 3"};
        uistyle::property("Overlay view", "Which view's culling colours the AABB overlay: the camera, or one shadow cascade.\nRead back from the GPU culling, a few frames late.");
        ImGui::Combo("##overlayview", &in.overlayView, views, 1 + (int) std::min(cull.cascadeCount, maxShadowCascades));
        uistyle::property("Cascade frusta");
        uistyle::checkbox("##cascadefrusta", &in.showCascadeFrusta);
        uistyle::property("Colour meshlets",
                          "The meshletcull debug view: every meshlet of the camera's drawn instances, green kept, red outside the frustum,\n"
                          "blue facing away (normal cone), magenta hidden by depth, also seen through what hides it.\n"
                          "Freeze the frustum and move to see frustum and cone culling from outside. Instances culled whole aren't drawn.");
        uistyle::checkbox("##meshletcull", &in.meshletCullView);
        uistyle::property("Depth pyramid",
                          "The hzb view mode: occlusion's depth pyramid at one level, each texel the farthest depth it covers (white near,\n"
                          "black far or empty). Level 0 is the depth's size rounded down to powers of two, each next level half that; an\n"
                          "instance or meshlet is tested at the level where its screen rectangle covers at most 2x2 texels.");
        uistyle::checkbox("##pyramid", &in.pyramidView);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        uistyle::sliderInt("##pyramidlevel", &in.pyramidLevel, 0, 15, "level %d");
        uistyle::endProperties();
    }

    // The camera, step by step: the scene, what instance culling keeps (the meshlets the task shaders test), what meshlet culling draws.
    ImGui::SeparatorText("Camera");
    const auto& meshlets = cull.cameraMeshlets;
    if (ImGui::BeginTable("camerasteps", 4, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("");
        ImGui::TableSetupColumn("instances");
        ImGui::TableSetupColumn("meshlets");
        ImGui::TableSetupColumn("triangles");
        ImGui::TableHeadersRow();
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Scene");
        ImGui::TableNextColumn();
        ImGui::Text("%u", cull.instances);
        ImGui::TableNextColumn();
        ImGui::Text("%llu", (unsigned long long) cull.sceneMeshlets);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Every live instance's meshlets: with cluster LOD, every cluster of every DAG depth, each a work item.\n"
                              "%llu of them are depth 0, the meshes' own triangles.",
                              (unsigned long long) cull.sceneOriginalMeshlets);
        }
        ImGui::TableNextColumn();
        ImGui::Text("%llu", (unsigned long long) cull.sceneTriangles);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Instance culling kept");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Instances drawn (both of occlusion's phases), the meshlets their task shaders test, and their triangles.");
        }
        ImGui::TableNextColumn();
        ImGui::Text("%u", cull.cameraDrawn);
        ImGui::TableNextColumn();
        ImGui::Text("%u", meshlets.tested);
        ImGui::TableNextColumn();
        ImGui::Text("%llu (%.0f%%)", (unsigned long long) cull.cameraInstanceTriangles, percentOf(cull.cameraInstanceTriangles, cull.sceneTriangles));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Cluster LOD selected");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("The meshlets cluster LOD selects, before any meshlet culling: the tested ones less those it rejects (LOD-rejected),\n"
                              "the clusters of a DAG depth other than the one the cut through the mesh draws here. Never counted as culled.\n"
                              "Left out by depth: the clusters of the DAG depths instance culling found no cluster of could be selected from the\n"
                              "main camera; they never became work items, so the task shaders didn't test them.");
        }
        ImGui::TableNextColumn();
        ImGui::TextDisabled("-");
        ImGui::TableNextColumn();
        ImGui::Text("%u (%u LOD-rejected, %u left out by depth)", meshlets.tested - meshlets.lodRejected, meshlets.lodRejected, meshlets.depthSkipped);
        ImGui::TableNextColumn();
        ImGui::TextDisabled("-");
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Drawn");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("What the geometry pass's task shaders kept of those meshlets, and their triangles.");
        }
        ImGui::TableNextColumn();
        ImGui::TextDisabled("-");
        ImGui::TableNextColumn();
        ImGui::Text("%u", meshlets.drawn);
        ImGui::TableNextColumn();
        ImGui::Text("%llu (%.0f%%)", (unsigned long long) cull.cameraTriangles, percentOf(cull.cameraTriangles, cull.sceneTriangles));
        ImGui::EndTable();
    }
    ImGui::Text("Instances culled: %u frustum, %u occluded, %u LOD level not drawn", cull.cameraCulled, cull.occluded, cull.lodDropped);
    helpMarker("Frustum: outside the camera's frustum. Occluded: hidden by the depth pyramid in occlusion's second phase (one drawn\n"
               "in the first phase, visible last frame, counts as drawn too). LOD level not drawn: slots of LOD-group levels\n"
               "their group doesn't draw this frame (the GPU picked another level); in no view.");
    ImGui::Text("Meshlets culled: %u frustum, %u cone, %u depth", meshlets.frustumCulled, meshlets.coneCulled, meshlets.occluded);
    helpMarker("Up to 64 vertices and 124 triangles each, culled by the geometry pass's task shaders: the meshlet's sphere against\n"
               "the frustum; the normal cone, when every triangle faces away (single-sided surfaces); and with occlusion on, the\n"
               "sphere's box against the depth pyramid (the second phase's meshlets, or every meshlet after a depth prepass).");
    if (!in.enabled) {
        ImGui::TextDisabled("Culling off: everything is drawn.");
    }
    if (cull.occlusion) {
        ImGui::Text("Occlusion: %u instances drawn first (visible last frame), %u second", cull.earlyDrawn, cull.lateDrawn);
        const char* depthFrom = "the rendered camera's geometry pass";
        if (cull.occlusionCullCamera) {
            depthFrom = "the culling camera's own";
        } else if (in.depthPrepass) {
            depthFrom = "the rendered camera's depth prepass";
        }
        ImGui::Text("Occlusion depth: %s", depthFrom);
        helpMarker("While the culling camera isn't the rendered one (a debug camera, a frozen frustum), occlusion's depth is drawn from\n"
                   "the culling camera into a depth buffer of its own (depth.cull), so what is culled is what that camera would cull;\n"
                   "the rendered view then draws without a depth prepass.");
    } else {
        ImGui::TextDisabled("Occlusion: off this frame");
    }

    // The cascades: every instance (a prim's submesh), culled by its box, its meshlets frustum-tested by the shadow pass.
    ImGui::SeparatorText("Shadow cascades");
    if (cull.cascadeCount == 0) {
        ImGui::TextDisabled("No cascades this frame.");
    } else if (ImGui::BeginTable("cascadesteps", 9, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("cascade");
        ImGui::TableSetupColumn("instances");
        ImGui::TableSetupColumn("culled");
        ImGui::TableSetupColumn("depth-skipped");
        ImGui::TableSetupColumn("LOD-rejected");
        ImGui::TableSetupColumn("meshlets");
        ImGui::TableSetupColumn("culled");
        ImGui::TableSetupColumn("kept tris");
        ImGui::TableSetupColumn("drawn tris");
        ImGui::TableHeadersRow();
        for (uint32_t c = 0; c < cull.cascadeCount && c < maxShadowCascades; c++) {
            const auto& m = cull.cascadeMeshlets[c];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%u", c);
            ImGui::TableNextColumn();
            ImGui::Text("%u", cull.cascadeDrawn[c]);
            ImGui::TableNextColumn();
            ImGui::Text("%u", cull.cascadeCulled[c]);
            ImGui::TableNextColumn();
            ImGui::Text("%u", m.depthSkipped);
            ImGui::TableNextColumn();
            ImGui::Text("%u", m.lodRejected);
            ImGui::TableNextColumn();
            ImGui::Text("%u", m.drawn);
            ImGui::TableNextColumn();
            ImGui::Text("%u", m.frustumCulled);
            ImGui::TableNextColumn();
            ImGui::Text("%llu", (unsigned long long) cull.cascadeInstanceTriangles[c]);
            ImGui::TableNextColumn();
            ImGui::Text("%llu", (unsigned long long) cull.cascadeTriangles[c]);
        }
        ImGui::EndTable();
    }
    helpMarker("Instances: the submesh instances the shadow pass draws, culled against the cascade's frustum. Depth-skipped: the\n"
               "clusters of DAG depths instance culling left out, from the main camera. LOD-rejected: the clusters cluster LOD\n"
               "did not select among the rest, from the main camera as the camera's are. Meshlets: those\n"
               "the shadow pass's task shaders drew and culled by the cascade's frustum (no cone: both faces cast; no occlusion).\n"
               "Kept tris: the drawn instances' triangles; drawn tris: what meshlet culling kept of them.");

    uistyle::endPanel();
    ImGui::End();
}
