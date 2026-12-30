#version 450
#extension GL_EXT_nonuniform_qualifier : require

#extension GL_GOOGLE_include_directive : require
layout(set = 0, binding = 1) uniform sampler2D textures[1024];

#include "material.glsl"
#include "albedo.glsl"
layout(location = 0) in vec3 fragNormal;
layout(location = 1) in vec3 fragColor;
layout(location = 2) in vec2 fragTexCoord;
layout(location = 3) flat in uint fragMaterial;
layout(location = 4) flat in uint fragInstance;
// x the LOD tag (lodTag); y the fade coverage, for the cutout variants: an opaque draw never fades (lodfade.glsl).
layout(location = 5) flat in uvec2 fragLod;

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out uint outInstance;
layout(location = 3) out vec4 outMaterial;

#include "surface.glsl"

void main() {
    vec3 n;
    sampleSurface(fragMaterial, fragTexCoord, gl_FrontFacing ? fragNormal : -fragNormal, outMaterial, n);
    outAlbedo = sampleAlbedo(fragMaterial, fragTexCoord, fragColor);
    outNormal = vec4(n * 0.5 + 0.5, float(fragLod.x));
    outInstance = fragInstance;
}
