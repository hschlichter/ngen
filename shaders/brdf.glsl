// The analytic environment BRDF uses the Karis approximation.
vec3 environmentBrdf(vec3 f0, float roughness, float nv) {
    vec4 r = roughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float a004 = min(r.x * r.x, exp2(-9.28 * clamp(nv, 0.0, 1.0))) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return clamp(f0 * ab.x + ab.y, 0.0, 1.0);
}

struct DirectLight {
    vec3 diffuse;
    vec3 specular;
};

DirectLight directGgx(vec3 n, vec3 v, vec3 l, vec3 albedo, vec4 surface, float radiusSin) {
    float nl = clamp(dot(n, l), 0.0, 1.0);
    float nv = clamp(dot(n, v), 0.0, 1.0);
    vec3 sum = v + l;
    if (nl <= 0.0 || nv <= 0.0 || dot(sum, sum) < 1e-8) {
        return DirectLight(vec3(0.0), vec3(0.0));
    }
    vec3 h = normalize(sum);
    float nh = clamp(dot(n, h), 0.0, 1.0);
    float vh = clamp(dot(v, h), 0.0, 1.0);
    float alpha = max(surface.r * surface.r, max(radiusSin, 0.001));
    float a2 = alpha * alpha;
    float d = (1.0 - nh * nh) + a2 * nh * nh;
    float distribution = a2 / (PI * d * d);
    float lambdaV = nl * sqrt(nv * nv * (1.0 - a2) + a2);
    float lambdaL = nv * sqrt(nl * nl * (1.0 - a2) + a2);
    float visibility = 0.5 / max(lambdaV + lambdaL, 1e-7);
    vec3 f0 = mix(vec3(surface.a), albedo, surface.g);
    vec3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    vec3 diffuse = albedo * (1.0 - fresnel) * (1.0 - surface.g) / PI;
    return DirectLight(diffuse * nl, fresnel * (distribution * visibility * nl));
}
