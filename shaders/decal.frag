#version 450
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_GOOGLE_include_directive : require

// The decal pass: a decal's base colour, roughness, metalness and occlusion, with its opacity as alpha, which the blend mixes them into the
// G-buffer by. The targets keep their own alphas (the mip level, F0).

layout(set = 0, binding = 1) uniform sampler2D textures[1024];

#include "material.glsl"
#include "albedo.glsl"

layout(location = 0) in vec3 fragNormal;
layout(location = 1) in vec3 fragColor;
layout(location = 2) in vec2 fragTexCoord;
layout(location = 3) flat in uint fragMaterial;
layout(location = 5) flat in uvec2 fragLod; // y the fade coverage as float bits (lodfade.glsl)

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outMaterial;

#include "surface.glsl"

// The share of the decal its LOD group's fade shows: all of it when the group isn't fading, the share for the level fading in, the rest
// for the level drawn. A solid surface dithers instead; a decal is blended anyway.
float fadeShare(float coverage) {
    if (coverage > 1.5) {
        return 1.0;
    }
    return coverage >= 0.0 ? coverage : 1.0 + coverage;
}

void main() {
    vec3 n;
    vec4 surface;
    sampleSurface(fragMaterial, fragTexCoord, fragNormal, surface, n);
    vec3 color = sampleAlbedo(fragMaterial, fragTexCoord, fragColor).rgb;
    // A constant opacity is the bias alone (GpuScene::materialRecord).
    uint slot = materials.data[fragMaterial].opacityTexture;
    uint channel = materials.data[fragMaterial].opacityInfo & 3u;
    float opacity = texture(textures[nonuniformEXT(slot)], materialUv(fragMaterial, fragTexCoord))[channel];
    opacity = opacity * materials.data[fragMaterial].opacityScale + materials.data[fragMaterial].opacityBias;
    opacity = clamp(opacity, 0.0, 1.0) * fadeShare(uintBitsToFloat(fragLod.y));
    outAlbedo = vec4(color, opacity);
    outMaterial = vec4(surface.rgb, opacity);
}
