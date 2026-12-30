// Calculate derivatives before the cutout test.
layout(location = 6) in vec4 fragWorld;

vec3 mappedNormal(vec3 n, vec3 local, vec3 dx, vec3 dy, vec2 du, vec2 dv) {
    // The mesh stores one minus V. Restore the authored V direction for the tangent frame.
    du.y = -du.y;
    dv.y = -dv.y;
    float det = du.x * dv.y - du.y * dv.x;
    if (det * det <= 1e-10 * dot(du, du) * dot(dv, dv)) {
        return n;
    }
    vec3 t = (dx * dv.y - dy * du.y) * sign(det);
    vec3 b = (dy * du.x - dx * dv.x) * sign(det);
    t -= n * dot(n, t);
    if (dot(t, t) <= 1e-20 || dot(local, local) <= 1e-12) {
        return n;
    }
    t = normalize(t);
    vec3 perpendicular = cross(n, t);
    float orientation = dot(perpendicular, b);
    if (abs(orientation) <= 1e-10) {
        return n;
    }
    return normalize(t * local.x + perpendicular * (sign(orientation) * local.y) + n * local.z);
}

void sampleSurface(uint index, vec2 texCoord, vec3 normal, out vec4 surface, out vec3 n) {
    vec2 uv = materialUv(index, texCoord);
    vec2 du = dFdx(uv);
    vec2 dv = dFdy(uv);
    vec3 dx = dFdx(fragWorld.xyz);
    vec3 dy = dFdy(fragWorld.xyz);
    surface = materials.data[index].surface;
    uvec3 maps = materials.data[index].scalarTextures;
    for (uint i = 0u; i < 3u; ++i) {
        if (maps[i] != 0u) {
            uint channel = (materials.data[index].channels >> (2u * i)) & 3u;
            float sampleValue = textureGrad(textures[nonuniformEXT(maps[i])], uv, du, dv)[channel];
            surface[i] = sampleValue * materials.data[index].scalarScale[i] + materials.data[index].scalarBias[i];
        }
    }
    n = dot(normal, normal) < 0.0001 ? vec3(0.0, 1.0, 0.0) : normalize(normal);
    if (fragWorld.w > 0.5 && materials.data[index].hasNormal != 0u) {
        uint slot = materials.data[index].normalTexture;
        vec3 local = materials.data[index].normalBias.xyz;
        if (slot != 0u) {
            local += textureGrad(textures[nonuniformEXT(slot)], uv, du, dv).xyz * materials.data[index].normalScale.xyz;
        }
        n = mappedNormal(n, local, dx, dy, du, dv);
    }
}
