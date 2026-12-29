vec4 sampleAlbedo(uint index, vec2 uv, vec3 color) {
    uint slot = materials.data[index].baseColorTexture;
    vec2 coord = materialUv(index, uv);
    vec3 texel = texture(textures[nonuniformEXT(slot)], coord).rgb;
    vec3 scaled = texel * materials.data[index].baseColorScale.rgb + materials.data[index].baseColorBias.rgb;
    float lod = textureQueryLod(textures[nonuniformEXT(slot)], coord).x;
    return vec4((index == 0u ? texel : scaled) * color, clamp(lod / 16.0, 0.0, 1.0));
}
