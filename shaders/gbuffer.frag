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

void main() {
    outAlbedo = sampleAlbedo(fragMaterial, fragTexCoord, fragColor);

    vec3 n = fragNormal;
    if (dot(n, n) < 0.0001) {
        n = vec3(0.0, 1.0, 0.0);
    }
    // Alpha carries the drawn LOD level + 1 (0 under no LOD root), for the LOD level view.
    outNormal = vec4(normalize(n) * 0.5 + 0.5, float(fragLod.x));
    outInstance = fragInstance;
    outMaterial = materials.data[fragMaterial].surface;
}
