#pragma once

#include "assetlibrary.h"
#include "scenehandles.h"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <vector>

enum class TextureForm : uint8_t {
    Generated,
    Colour,
    Raw,
    RawNormal,
    Sky,
    Specular,
};

inline constexpr std::array textureFormNames = {"generated", "colour", "raw", "raw-normal", "sky", "specular"};

enum class TextureFormat : uint8_t {
    Rgba8Unorm,
    Rgba8Srgb, // an image's colour
    Rgb9e5,    // HDR linear radiance, shared exponent (a dome light's lat-long sky)
};

// A texture: 4-byte texels, every mip level packed in order, level 0 first (as the texture packer writes it, or a generated 1x1). An HDR
// source image carries its irradiance: 9 spherical-harmonic coefficients of the light it casts, in its own frame (packedtexture.h).
struct TextureDesc {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mipLevels = 1;
    TextureFormat format = TextureFormat::Rgba8Srgb;
    TextureForm form = TextureForm::Generated;
    std::vector<std::byte> levels;
    std::optional<std::array<glm::vec3, 9>> irradiance;
};

struct TextureTransform {
    glm::vec3 row0 = {1.0f, 0.0f, 0.0f};
    glm::vec3 row1 = {0.0f, 1.0f, 0.0f};

    auto operator==(const TextureTransform&) const -> bool = default;
};

enum class TextureWrap : uint8_t {
    Repeat,
    Clamp,
    Mirror,
};

struct TextureAddress {
    TextureWrap s = TextureWrap::Repeat;
    TextureWrap t = TextureWrap::Repeat;

    auto operator<=>(const TextureAddress&) const = default;
};

struct MaterialMap {
    TextureHandle texture;
    TextureAddress address;
    uint32_t channel = 0;
    glm::vec3 scale = glm::vec3(1.0f);
    glm::vec3 bias = glm::vec3(0.0f);

    auto operator==(const MaterialMap&) const -> bool = default;
};

struct MaterialDesc {
    std::array<MaterialMap, 3> scalarMaps;
    MaterialMap normalMap;
    glm::vec3 tangentNormal = {0.0f, 0.0f, 1.0f};
    TextureAddress baseColorAddress;
    TextureAddress opacityAddress;
    TextureTransform uv;
    float roughness = 0.5f;
    float metallic = 0.0f;
    float occlusion = 1.0f;
    float ior = 1.5f;
    glm::vec4 baseColorScale = glm::vec4(1.0f);
    glm::vec4 baseColorBias = glm::vec4(0.0f);
    float opacityScale = 1.0f;
    float opacityBias = 0.0f;
    glm::vec4 baseColorFactor = glm::vec4(1.0f);
    // The base colour texture: a texture asset, or the generated 1x1 of the constant colour.
    TextureHandle baseColorTexture;
    // The mask and colour can use the same texture handle with different address modes.
    float opacityThreshold = 0.0f;
    float opacity = 1.0f;
    uint32_t opacityChannel = 0; // 0 r, 1 g, 2 b, 3 a
    TextureHandle opacityTexture;
    // The surface is blended into the one behind it by its opacity, before lighting (UsdPreviewSurface's opacityMode "presence" without a
    // threshold). Never with cutout().
    bool decal = false;

    struct Binding {
        TextureHandle texture;
        TextureAddress address;
        auto operator==(const Binding&) const -> bool = default;
    };

    auto bindings() const -> std::array<Binding, 6> {
        std::array<Binding, 6> result = {};
        result[0] = {baseColorTexture, baseColorAddress};
        result[1] = {opacityTexture, opacityAddress};
        result[2] = {normalMap.texture, normalMap.address};
        for (size_t i = 0; i < scalarMaps.size(); i++) {
            result[i + 3] = {scalarMaps[i].texture, scalarMaps[i].address};
        }
        return result;
    }

    auto cutout() const -> bool { return opacityThreshold > 0.0f; }
    auto operator==(const MaterialDesc&) const -> bool = default;
};

// Materials by material asset id, or by display colour for prims without one.
using MaterialLibrary = AssetLibrary<MaterialHandle, MaterialDesc>;
// Textures by texture asset id, or by colour for the generated 1x1s; shared by the materials naming them.
using TextureLibrary = AssetLibrary<TextureHandle, TextureDesc>;
