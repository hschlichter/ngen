struct Material {
    uint baseColorTexture;
    uint opacityTexture;
    uint opacityInfo;
    float opacityThreshold;
    vec4 baseColorScale;
    vec4 baseColorBias;
    vec3 uvRow0;
    float opacityScale;
    vec3 uvRow1;
    float opacityBias;
    vec4 surface;
    uvec3 scalarTextures;
    uint channels;
    vec3 scalarScale;
    uint normalTexture;
    vec3 scalarBias;
    uint hasNormal;
    vec4 normalScale;
    vec4 normalBias;
};

layout(std430, set = 0, binding = 3) readonly buffer Materials {
    Material data[];
} materials;

vec2 materialUv(uint index, vec2 uv) {
    vec3 p = vec3(uv, 1.0);
    return vec2(dot(materials.data[index].uvRow0, p), dot(materials.data[index].uvRow1, p));
}
