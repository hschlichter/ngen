vec3 pbrNeutral(vec3 colour) {
    float x = min(colour.r, min(colour.g, colour.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    colour -= offset;
    float peak = max(colour.r, max(colour.g, colour.b));
    const float start = 0.76;
    if (peak < start) {
        return colour;
    }
    const float d = 1.0 - start;
    float compressed = 1.0 - d * d / (peak + d - start);
    colour *= compressed / peak;
    float white = 1.0 - 1.0 / (0.15 * (peak - compressed) + 1.0);
    return mix(colour, vec3(compressed), white);
}

vec3 displayColour(vec3 radiance, int mode) {
    vec3 exposed = max(radiance, vec3(0.0)) * light.display.x;
    if (mode == 17) {
        float luminance = dot(exposed, vec3(0.2126, 0.7152, 0.0722));
        float stops = log2(max(luminance, 1e-8) / 0.18);
        vec3 limit = stops < 0.0 ? vec3(0, 0, 1) : vec3(1, 0, 0);
        return mix(vec3(0, 1, 0), limit, clamp(abs(stops) / 4.0, 0.0, 1.0));
    }
    return light.display.y > 0.5 ? pbrNeutral(exposed) : exposed;
}

vec3 encodeDisplaySrgb(vec3 rgb) {
    vec3 x = clamp(rgb, 0.0, 1.0);
    return mix(1.055 * pow(x, vec3(1.0 / 2.4)) - 0.055, 12.92 * x, lessThanEqual(x, vec3(0.0031308)));
}
