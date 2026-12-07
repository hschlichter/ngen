// Cluster LOD's error on screen, shared by the task shader's selection per cluster (meshlet.glsl, clusterSelected) and the instance cull's
// depth range per instance (instancecull.comp, meshletRangeIn), so both measure an error the same way (src/renderer/README.md, "Cluster LOD").
//
// eye: the main camera's position (xyz) and the threshold as a fraction of the view height (w). projection: the projection's |[1][1]| * 0.5
// (x), the near plane (y), 1 when selection is on (z), 1 when the instance cull keeps only the depths selection could pick (w). Both are the
// culling parameters' clusterLodEye and clusterLodProjection.

// A simplification error in world units, at a distance from the eye, as a fraction of the view height (clusterlod.h's estimate: no
// perspective distortion). A distance under the near plane counts as the near plane.
float clusterLodScreenError(float worldError, float distance, vec4 projection) {
    return worldError / max(distance, projection.y) * projection.x;
}

// A terminal group's parent error: FLT_MAX, past any error that shows.
bool clusterLodTerminal(float parentError) {
    return parentError >= 3.0e38;
}
