// Cutout opacity, shared by every pipeline that draws cutout materials and by the debug views (src/renderer/README.md, "Cutout
// materials"). The includer declares the material table (`materials`, GpuMaterial) and the texture array (`textures`).
//
// The texture format controls colour conversion. The opacity channel selects one component of the sample.

// Whether a fragment of this material at uv is cut away.
bool cutAway(uint material, vec2 uv) {
    float threshold = materials.data[material].opacityThreshold;
    if (threshold <= 0.0) {
        return false;
    }
    uint slot = materials.data[material].opacityTexture;
    if (slot == 0u) {
        return true;
    }
    uint info = materials.data[material].opacityInfo;
    uint channel = info & 3u;
    // Non-uniform: a draw spans many materials (the includer enables GL_EXT_nonuniform_qualifier).
    float value = texture(textures[nonuniformEXT(slot)], materialUv(material, uv))[channel];
    value = value * materials.data[material].opacityScale + materials.data[material].opacityBias;
    return value < threshold;
}
