#version 450
#extension GL_GOOGLE_include_directive : require

layout(set = 0, binding = 0) uniform sampler2D gbufferAlbedo;
layout(set = 0, binding = 1) uniform sampler2D gbufferNormal;
layout(set = 0, binding = 2) uniform LightUBO {
    vec4 display;
    vec4 renderEye;
    ivec4 directLights; // x = count, y = the one the shadow cascades are fitted to, -1 for none
    vec4 depthParams;
    vec4 shadowTint;
    mat4 invViewProj;
    mat4 cascadeViewProj[4];
    vec4 cascadeRects[4];
    vec4 cascadeSplits;
    vec4 cascadeTexelDepth;
    vec4 cascadeTexelWorld;
    vec4 cascadeParams; // x = count (0: no light casts shadows), y = pcf, z = atlas size
    vec4 ambientUp;     // xyz = the scene's up axis
    vec4 skyAmbient;    // the preview's fill on faces turned up; zero in scene mode
    vec4 groundAmbient; // the preview's fill on faces turned down
    vec4 cascadeEye;    // xyz = the eye the cascades were fitted from, w = 1 when it isn't the camera rendered from
    vec4 cascadeForward;
    vec4 skyRadiance;      // xyz = the sky's scale, w = 0 without a sky, 1 for diffuse light, 2 for reflections
    mat4 skyToImage;       // upper 3x3: a world direction into the sky image's frame (pole +Z)
    vec4 skyIrradiance[9]; // the sky's irradiance: spherical-harmonic coefficients in the image's frame
} light;
layout(set = 0, binding = 3) uniform sampler2D gbufferDepth;
layout(set = 0, binding = 4) uniform sampler2D shadowMap;          // atlas, plain reads
layout(set = 0, binding = 5) uniform sampler2DShadow shadowMapCmp; // atlas, hardware compare
layout(set = 0, binding = 6) uniform sampler2D skyImage;           // the sky: an HDR lat-long, pole +Z
layout(set = 0, binding = 7) uniform sampler2D hzb;                // the depth pyramid in the Hzb view; else the depth, unread

layout(set = 0, binding = 8) uniform sampler2D gbufferMaterial;
layout(set = 0, binding = 9) uniform sampler2D reflectionImage;

// GpuDirectLight (src/renderer/directlights.h).
struct SceneLight {
    vec4 directionOrPosition; // w = 0: the unit direction towards a sun; w = 1: a point's world position
    vec4 strengthAndSize;     // rgb = the light at a surface facing it (a point's at one metre); w = a sun's angular radius' sine, a point's least distance
};
layout(std430, set = 0, binding = 10) readonly buffer DirectLights {
    SceneLight directLights[];
};

layout(push_constant) uniform Push {
    int viewMode;
    int showOverlay;
    int showShadowOverlay;
    int lodFlash;        // 1: tint the meshes of a LOD group flashing for a pop (the LOD tag's 64), over any view
    int lodColorByDepth; // the LOD Level view's colour: 0 by the drawn level, 1 by how many LOD roots deep
    int hzbLevel;        // the Hzb view's pyramid level; -1 while the pyramid wasn't built this frame
} push;

layout(location = 0) in vec2 fragTexCoord;
layout(location = 0) out vec4 outColor;

const float STRIP_HEIGHT = 0.25;
const float GBUFFER_PREVIEW_WIDTH = 0.25;
const float SHADOW_PREVIEW_WIDTH = 0.2;
const float BORDER = 0.003;
// How strongly a debug layer's colour (the LOD Level view's) covers the lit image under it.
const float LAYER_OPACITY = 0.5;
const int NUM_GBUFFER_PREVIEWS = 4;
const int NUM_SHADOW_PREVIEWS = 3;

// The camera's depth is reversed with no far plane: depth = near / view distance, 0 at infinity.
float linearizeDepth(float d) {
    float near = light.depthParams.x;
    return near / max(d, 1e-30);
}

const vec3 BACKGROUND_COLOR = vec3(0.12, 0.12, 0.15);
const float PI = 3.14159265358979;
#include "brdf.glsl"
#include "tonemap.glsl"

bool hasSky() {
    return light.skyRadiance.w > 0.5;
}

// The sky's radiance in a world direction: the lat-long image's frame has its pole on +Z, row 0 the zenith, column 0 longitude +π,
// longitude 0 toward −Y and π/2 toward +X (UsdLux's lat-long).
vec2 skyUv(vec3 worldDir) {
    vec3 d = normalize(mat3(light.skyToImage) * worldDir);
    float longitude = dot(d.xy, d.xy) > 1e-16 ? atan(d.x, -d.y) : 0.0;
    return vec2((PI - longitude) / (2.0 * PI), acos(clamp(d.z, -1.0, 1.0)) / PI);
}

vec3 skyRadianceToward(vec3 worldDir) {
    return textureLod(skyImage, skyUv(worldDir), 0.0).rgb * light.skyRadiance.rgb;
}

// The light the sky casts on a surface facing a world direction (irradiance), from its spherical harmonics.
vec3 skyIrradianceToward(vec3 worldNormal) {
    vec3 n = normalize(mat3(light.skyToImage) * worldNormal);
    vec3 e = light.skyIrradiance[0].rgb * 0.282095;
    e += light.skyIrradiance[1].rgb * (0.488603 * n.y);
    e += light.skyIrradiance[2].rgb * (0.488603 * n.z);
    e += light.skyIrradiance[3].rgb * (0.488603 * n.x);
    e += light.skyIrradiance[4].rgb * (1.092548 * n.x * n.y);
    e += light.skyIrradiance[5].rgb * (1.092548 * n.y * n.z);
    e += light.skyIrradiance[6].rgb * (0.315392 * (3.0 * n.z * n.z - 1.0));
    e += light.skyIrradiance[7].rgb * (1.092548 * n.x * n.z);
    e += light.skyIrradiance[8].rgb * (0.546274 * (n.x * n.x - n.y * n.y));
    return max(e, vec3(0.0)) * light.skyRadiance.rgb;
}

bool isBackground(vec2 uv) {
    return texture(gbufferDepth, uv).r <= 0.0;
}

// Reconstruct world-space position from screen UV + sampled depth using the inverse
// of (proj * view). Matches whatever Y convention the gbuffer was rendered with, since
// invViewProj came from the same matrices.
vec3 reconstructWorld(vec2 uv, float depth) {
    vec4 ndc = vec4(uv * 2.0 - 1.0, depth, 1.0);
    vec4 world = light.invViewProj * ndc;
    return world.xyz / world.w;
}

// Cascade for a view-space depth: the first whose split end is past it.
int cascadeFor(float viewDepth) {
    int count = int(light.cascadeParams.x);
    for (int c = 0; c < count - 1; c++) {
        if (viewDepth <= light.cascadeSplits[c]) {
            return c;
        }
    }
    return max(count - 1, 0);
}

// Returns 1.0 when lit, 0.0 when shadowed. Caller blends between the light's radiance
// and the UsdLuxShadowAPI shadowColor tint based on the result.
//
// Bias in texels: the receiver is pushed along its normal by a fraction of a shadow
// texel (normal offset), and the compared depth is moved toward the light by one to
// three texels of depth, more at grazing angles. Both scale with the cascade's texel
// size, so the near cascade gets a tiny bias and the far one enough to cover its
// coarser texels. Hardware compare with linear filtering gives bilinear PCF at one
// fetch; the 3x3 loop widens it. pcf off reads the depth and compares once.
float sampleShadow(vec3 worldPos, vec3 normal, float viewDepth) {
    if (light.cascadeParams.x < 0.5) {
        return 1.0; // no light casts shadows: the atlas holds nothing
    }
    int c = cascadeFor(viewDepth);
    vec3 N = normalize(normal);
    vec3 L = directLights[light.directLights.y].directionOrPosition.xyz;
    float nDotL = dot(N, L);
    if (nDotL <= 0.0) {
        return 0.0; // facing away from the light: shadowed, and the map compare would only show acne
    }
    float slope = clamp(1.0 - nDotL, 0.0, 1.0);
    float texelWorld = light.cascadeTexelWorld[c];
    vec3 offsetPos = worldPos + N * texelWorld * slope * 1.5;

    vec4 lightClip = light.cascadeViewProj[c] * vec4(offsetPos, 1.0);
    vec3 lightNdc = lightClip.xyz / lightClip.w;
    vec2 tileUV = lightNdc.xy * 0.5 + 0.5;
    if (any(lessThan(tileUV, vec2(0.0))) || any(greaterThan(tileUV, vec2(1.0))) || lightNdc.z < 0.0 || lightNdc.z > 1.0) {
        return 1.0; // outside the cascade: lit
    }
    vec4 rect = light.cascadeRects[c];
    float atlasTexel = 1.0 / light.cascadeParams.z;
    // Stay half a texel inside the tile so filtering never reads the neighbour cascade.
    vec2 uvMin = rect.xy + vec2(atlasTexel * 0.5);
    vec2 uvMax = rect.xy + rect.zw - vec2(atlasTexel * 0.5);
    vec2 uv = clamp(rect.xy + tileUV * rect.zw, uvMin, uvMax);

    float bias = light.cascadeTexelDepth[c] * (1.0 + 2.0 * slope);
    float ref = lightNdc.z - bias;
    if (light.cascadeParams.y < 0.5) {
        float sampled = texture(shadowMap, uv).r;
        return ref > sampled ? 0.0 : 1.0;
    }
    float lit = 0.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            vec2 tap = clamp(uv + vec2(x, y) * atlasTexel, uvMin, uvMax);
            lit += texture(shadowMapCmp, vec3(tap, ref));
        }
    }
    return lit / 9.0;
}

// The LOD Level view's colour for a normal target tag (lodTag in lodfade.glsl), laid over the lit colour, as lodLevelColor
// (src/ui/lodwindow.cpp) colours the LOD window's swatches. By level: the drawn level of the nearest LOD root, 0 red, 1 orange, 2 yellow,
// 3 green, 4 cyan, 5 blue, 6 magenta, 7 and up white; an index within that root, so a region's level 1 and a tile's level 1 are different
// resolutions. By depth: how many LOD roots the draw is under (the tag from 128 up), 1 blue, 2 green, 3 orange, 4 and more magenta. Grey
// under no LOD root. A LOD group at a forced level is striped diagonally, one drawing another level than it wants checkered.
vec3 lodLevelTint(int tag) {
    const vec3 levelRamp[8] = vec3[](vec3(1.0, 0.0, 0.0), vec3(1.0, 0.5, 0.0), vec3(1.0, 1.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 1.0, 1.0), vec3(0.0, 0.0, 1.0), vec3(1.0, 0.0, 1.0), vec3(1.0, 1.0, 1.0));
    const vec3 depthHues[4] = vec3[](vec3(0.25, 0.5, 1.0), vec3(0.2, 0.85, 0.25), vec3(1.0, 0.55, 0.05), vec3(0.9, 0.2, 0.9));
    int level = tag & 15;
    int depth = tag >> 7;
    vec3 color = vec3(0.5);
    if (level > 0 && push.lodColorByDepth == 1) {
        color = depthHues[clamp(depth, 1, 4) - 1];
    } else if (level > 0) {
        color = levelRamp[min(level - 1, 7)];
    }
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    if ((tag & 16) != 0 && ((pixel.x + pixel.y) / 6) % 2 == 0) {
        color *= 0.35;
    }
    if ((tag & 32) != 0 && ((pixel.x / 8) + (pixel.y / 8)) % 2 == 0) {
        color = mix(color, vec3(0.0), 0.6);
    }
    return color;
}

// A reversed-Z depth as the depth view shows it: white near, black at the preview's far end and where nothing is drawn, on a log scale.
vec3 depthShade(float d) {
    if (d <= 0.0) {
        return vec3(0.0);
    }
    float near = light.depthParams.x;
    float far = light.depthParams.y;
    float lin = linearizeDepth(d);
    float v = 1.0 - clamp(log(lin / near) / log(far / near), 0.0, 1.0);
    return vec3(v);
}

// The Hzb view: the depth pyramid's texel under the pixel at the chosen level (the last one past it), each texel the farthest depth it
// covers. The pyramid spans the whole view; its mip 0 is the depth's size rounded down to powers of two.
vec3 sampleHzb(vec2 uv) {
    if (push.hzbLevel < 0) {
        return vec3(0.3, 0.0, 0.0);
    }
    int level = min(push.hzbLevel, textureQueryLevels(hzb) - 1);
    ivec2 size = textureSize(hzb, level);
    ivec2 texel = min(ivec2(uv * vec2(size)), size - 1);
    return depthShade(texelFetch(hzb, texel, level).r);
}

vec3 sampleBuffer(int mode, vec2 uv, bool preview) {
    if (mode == 3) {
        return depthShade(texture(gbufferDepth, uv).r);
    }
    if (mode == 11) {
        return sampleHzb(uv);
    }
    if (mode == 5) {
        // Raw shadow map visualization: screen UV → shadow map UV.
        return vec3(texture(shadowMap, uv).r);
    }
    if (isBackground(uv)) {
        // The lit view shows the sky where nothing is drawn: the view ray through the pixel, from two depths (the far plane is at infinity).
        if ((mode == 0 || mode == 17) && hasSky()) {
            vec3 sky = skyRadianceToward(reconstructWorld(uv, 0.5) - reconstructWorld(uv, 1.0));
            return preview ? sky : displayColour(sky, mode);
        }
        return BACKGROUND_COLOR;
    }
    vec4 albedoSample = texture(gbufferAlbedo, uv);
    vec3 albedo = albedoSample.rgb;
    if (mode == 1) return albedo;
    if (mode == 8) {
        // Mip level from the gbuffer alpha: 0 red, 1 orange, 2 yellow, 3 green, 4 cyan,
        // 5 blue, 6 magenta, 7 and up white, blended between levels.
        const vec3 ramp[8] = vec3[](vec3(1.0, 0.0, 0.0), vec3(1.0, 0.5, 0.0), vec3(1.0, 1.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 1.0, 1.0), vec3(0.0, 0.0, 1.0), vec3(1.0, 0.0, 1.0), vec3(1.0, 1.0, 1.0));
        float lod = albedoSample.a * 16.0;
        int i = int(clamp(floor(lod), 0.0, 7.0));
        int j = min(i + 1, 7);
        return mix(ramp[i], ramp[j], clamp(lod - float(i), 0.0, 1.0));
    }
    vec4 normalSample = texture(gbufferNormal, uv);
    vec3 normal = normalSample.rgb * 2.0 - 1.0;
    if (mode == 2) return normalize(normal) * 0.5 + 0.5;
    float depth = texture(gbufferDepth, uv).r;
    vec4 surface = texture(gbufferMaterial, uv);
    if (mode >= 12 && mode <= 14) {
        return vec3(surface[mode - 12]);
    }

    vec3 worldPos = reconstructWorld(uv, depth);
    // The depth that picks the cascade: from the camera the cascades were fitted to, which a debug camera rendered from isn't.
    float viewDepth = light.cascadeEye.w > 0.5 ? dot(worldPos - light.cascadeEye.xyz, light.cascadeForward.xyz) : linearizeDepth(depth);
    float shadow = sampleShadow(worldPos, normal, viewDepth);
    // shadow factor per channel: full light where lit, shadowTint where shadowed
    vec3 shadowFactor = mix(light.shadowTint.rgb, vec3(1.0), shadow);
    if (mode == 4) return vec3(shadow);
    if (mode == 6) {
        // Visualize where this fragment lands in its cascade's UV space.
        // Red = shadowUV.x, Green = shadowUV.y, Blue = 1 if inside frustum else 0. Black without a cascade.
        if (light.cascadeParams.x < 0.5) {
            return vec3(0.0);
        }
        vec4 lightClip = light.cascadeViewProj[cascadeFor(viewDepth)] * vec4(worldPos, 1.0);
        vec3 lightNdc = lightClip.xyz / lightClip.w;
        vec2 sUV = lightNdc.xy * 0.5 + 0.5;
        float inside = (all(greaterThanEqual(sUV, vec2(0.0))) && all(lessThanEqual(sUV, vec2(1.0)))) ? 1.0 : 0.0;
        return vec3(sUV, inside);
    }
    if (mode == 9) {
        // Cascade index: red, green, blue, yellow from near to far, dimmed by the lighting. Grey without a cascade.
        if (light.cascadeParams.x < 0.5) {
            return vec3(0.35);
        }
        const vec3 cascadeColors[4] = vec3[](vec3(1.0, 0.25, 0.25), vec3(0.25, 1.0, 0.25), vec3(0.25, 0.4, 1.0), vec3(1.0, 1.0, 0.25));
        float diffuse = max(dot(normalize(normal), directLights[light.directLights.y].directionOrPosition.xyz), 0.0);
        return cascadeColors[cascadeFor(viewDepth)] * (0.35 + 0.65 * diffuse * shadow);
    }
    if (mode == 7) {
        // Reconstructed world position mapped from world range [-sceneRadius, +sceneRadius]
        // to color [0, 1]. Scene origin is medium gray; red rising = +X, green = +Y, blue = +Z.
        // Saturates when world distance exceeds the hardcoded scale below. Tweak the scale
        // for scenes larger than ~50 units.
        return clamp(worldPos * (1.0 / 50.0) + 0.5, 0.0, 1.0);
    }

    vec3 N = normalize(normal);
    vec3 toEye = light.renderEye.xyz - worldPos;
    vec3 v = toEye * inversesqrt(max(dot(toEye, toEye), 1e-12));
    bool ggx = light.ambientUp.w > 0.5 || mode == 15 || mode == 16;

    // The direct lights, summed; only the one the cascades are fitted to is shadowed.
    vec3 directDiffuse = vec3(0.0);
    vec3 directSpecular = vec3(0.0);
    for (int i = 0; i < light.directLights.x; i++) {
        SceneLight source = directLights[i];
        vec3 toward = source.directionOrPosition.xyz;
        vec3 arriving = source.strengthAndSize.rgb;
        float radiusSin = source.strengthAndSize.w;
        if (source.directionOrPosition.w > 0.5) {
            toward -= worldPos;
            float distance2 = dot(toward, toward);
            if (distance2 < 1e-12) {
                continue; // at the point itself, light comes from no direction
            }
            float least = source.strengthAndSize.w;
            arriving /= max(distance2, least * least);
            toward *= inversesqrt(distance2);
            radiusSin = 0.0;
        }
        if (i == light.directLights.y) {
            arriving *= shadowFactor;
        }
        if (ggx) {
            DirectLight term = directGgx(N, v, toward, albedo, surface, radiusSin);
            directDiffuse += term.diffuse * arriving;
            directSpecular += term.specular * arriving;
        } else {
            directDiffuse += albedo * arriving * max(dot(N, toward), 0.0);
        }
    }
    if (mode == 15) {
        return directDiffuse;
    }
    if (mode == 16) {
        return directSpecular;
    }

    // The preview's fill: the sky's colour on faces turned up, the ground's on faces turned down, blended between, so faces out of the light
    // keep their shape. Zero in scene mode: a face no light of the scene reaches is black.
    float upness = dot(N, normalize(light.ambientUp.xyz)) * 0.5 + 0.5;
    vec3 ambient = mix(light.groundAmbient.rgb, light.skyAmbient.rgb, upness);

    vec3 lit;
    if (ggx) {
        vec3 incident = (hasSky() ? skyIrradianceToward(N) : ambient) / PI;
        vec3 indirect = albedo * (1.0 - surface.g) * incident;
        if (light.skyRadiance.w > 1.5) {
            vec3 f0 = mix(vec3(surface.a), albedo, surface.g);
            vec3 response = environmentBrdf(f0, surface.r, dot(N, v));
            float level = surface.r * float(textureQueryLevels(reflectionImage) - 1);
            vec2 reflectionUv = skyUv(reflect(-v, N));
            vec3 radiance = textureLod(reflectionImage, reflectionUv, level).rgb * light.skyRadiance.rgb;
            indirect = mix(indirect, radiance, response);
        }
        // Occlusion is of the surroundings: it dims the indirect light only.
        lit = directDiffuse + directSpecular + surface.b * indirect;
    } else if (hasSky()) {
        // A Lambert surface reflects albedo · E / π of the irradiance E.
        lit = albedo * skyIrradianceToward(N) / PI + directDiffuse;
    } else {
        lit = albedo * ambient + directDiffuse;
    }
    if (mode == 10) {
        return mix(lit, lodLevelTint(int(normalSample.a + 0.5)), LAYER_OPACITY);
    }
    return preview ? lit : displayColour(lit, mode);
}

void drawView() {
    vec2 uv = fragTexCoord;

    // Bottom strip: gbuffer overlay (albedo / normals / depth / lit).
    if (push.showOverlay == 1 && uv.y > (1.0 - STRIP_HEIGHT)) {
        float stripLocalY = (uv.y - (1.0 - STRIP_HEIGHT)) / STRIP_HEIGHT;
        float stripLocalX = uv.x;

        int previewIdx = int(floor(stripLocalX / GBUFFER_PREVIEW_WIDTH));
        if (previewIdx < NUM_GBUFFER_PREVIEWS) {
            float localX = (stripLocalX - float(previewIdx) * GBUFFER_PREVIEW_WIDTH) / GBUFFER_PREVIEW_WIDTH;
            float localY = stripLocalY;

            float bx = BORDER / GBUFFER_PREVIEW_WIDTH;
            float by = BORDER / STRIP_HEIGHT;
            if (localX < bx || localX > 1.0 - bx || localY < by || localY > 1.0 - by) {
                outColor = vec4(0.0, 0.0, 0.0, 1.0);
                return;
            }

            int modes[4] = int[4](1, 2, 3, 0); // albedo, normals, depth, lit
            vec2 sampleUV = vec2(localX, localY);
            outColor = vec4(sampleBuffer(modes[previewIdx], sampleUV, true), 1.0);
            return;
        }
    }

    // Top strip: shadow overlay (shadow map / shadow factor / shadow UV).
    if (push.showShadowOverlay == 1 && uv.y < STRIP_HEIGHT) {
        float stripLocalY = uv.y / STRIP_HEIGHT;
        float stripLocalX = uv.x;

        int previewIdx = int(floor(stripLocalX / SHADOW_PREVIEW_WIDTH));
        if (previewIdx < NUM_SHADOW_PREVIEWS) {
            float localX = (stripLocalX - float(previewIdx) * SHADOW_PREVIEW_WIDTH) / SHADOW_PREVIEW_WIDTH;
            float localY = stripLocalY;

            float bx = BORDER / SHADOW_PREVIEW_WIDTH;
            float by = BORDER / STRIP_HEIGHT;
            if (localX < bx || localX > 1.0 - bx || localY < by || localY > 1.0 - by) {
                outColor = vec4(0.0, 0.0, 0.0, 1.0);
                return;
            }

            int modes[3] = int[3](5, 4, 6); // shadow map, shadow factor, shadow UV
            vec2 sampleUV = vec2(localX, localY);
            outColor = vec4(sampleBuffer(modes[previewIdx], sampleUV, true), 1.0);
            return;
        }
    }

    outColor = vec4(sampleBuffer(push.viewMode, uv, false), 1.0);
    // The pop flash: a LOD group whose level changed without a fade, for half a second.
    if (push.lodFlash == 1 && !isBackground(uv) && (int(texture(gbufferNormal, uv).a + 0.5) & 64) != 0) {
        outColor.rgb = mix(outColor.rgb, vec3(1.0), 0.7);
    }
}

void main() {
    drawView();
    if (light.display.z > 0.5) {
        outColor.rgb = encodeDisplaySrgb(outColor.rgb);
    }
}
