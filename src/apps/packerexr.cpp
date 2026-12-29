// The EXR packer writes the original sky with diffuse irradiance or the reflection levels for a requested specular form.

#include "packedtexture.h"
#include "packer.h"
#include "profile.h"

// tinyexr inflates through stb's zlib: stb_image's decoder, and stb_image_write's encoder, which it names but the packer never calls.
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#define TINYEXR_USE_MINIZ 0
#define TINYEXR_USE_STB_ZLIB 1
#define TINYEXR_IMPLEMENTATION
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include <tinyexr.h>
#pragma clang diagnostic pop

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <format>
#include <fstream>
#include <glm/glm.hpp>
#include <numbers>
#include <print>
#include <span>
#include <string>
#include <vector>

namespace {

// The irradiance of a lat-long HDR image (linear RGB, `width` x `height`) in its own frame (packedtexture.h): the radiance projected on
// the 9 real spherical harmonics of bands 0 to 2, each texel weighted by its solid angle, then convolved with the cosine lobe.
auto latLongIrradiance(std::span<const float> rgb, uint32_t width, uint32_t height) -> PackedIrradiance {
    std::array<std::array<double, 3>, 9> radiance = {};
    auto pi = std::numbers::pi;
    for (uint32_t row = 0; row < height; row++) {
        double theta = pi * ((double) row + 0.5) / (double) height;
        double sinTheta = std::sin(theta);
        double z = std::cos(theta);
        double solidAngle = (2.0 * pi / (double) width) * (pi / (double) height) * sinTheta;
        for (uint32_t column = 0; column < width; column++) {
            double phi = pi - (2.0 * pi * ((double) column + 0.5) / (double) width);
            double x = sinTheta * std::sin(phi);
            double y = -sinTheta * std::cos(phi);
            std::array<double, 9> basis = {
                0.282095,
                0.488603 * y,
                0.488603 * z,
                0.488603 * x,
                1.092548 * x * y,
                1.092548 * y * z,
                0.315392 * ((3.0 * z * z) - 1.0),
                1.092548 * x * z,
                0.546274 * ((x * x) - (y * y)),
            };
            const float* texel = &rgb[(((size_t) row * width) + column) * 3];
            for (size_t i = 0; i < basis.size(); i++) {
                for (size_t c = 0; c < 3; c++) {
                    radiance[i][c] += (double) texel[c] * basis[i] * solidAngle;
                }
            }
        }
    }
    // The cosine lobe's band weights: π, 2π/3 and π/4.
    std::array<double, 9> band = {pi, 2.0 * pi / 3.0, 2.0 * pi / 3.0, 2.0 * pi / 3.0, pi / 4.0, pi / 4.0, pi / 4.0, pi / 4.0, pi / 4.0};
    PackedIrradiance out;
    for (size_t i = 0; i < 9; i++) {
        for (size_t c = 0; c < 3; c++) {
            out[(i * 3) + c] = (float) (radiance[i][c] * band[i]);
        }
    }
    return out;
}

constexpr float pi = std::numbers::pi_v<float>;

// Use the same image frame as the sky shader. Longitude wraps and latitude stops at the poles.
auto skySample(std::span<const float> rgb, int width, int height, float u, float v) -> glm::vec3 {
    float x = u * width - 0.5f;
    float y = v * height - 0.5f;
    int x0 = (int) std::floor(x);
    int y0 = (int) std::floor(y);
    auto texel = [&](int column, int row) {
        size_t offset = ((size_t) std::clamp(row, 0, height - 1) * width + (column + width) % width) * 3;
        return glm::vec3(rgb[offset], rgb[offset + 1], rgb[offset + 2]);
    };
    auto top = glm::mix(texel(x0, y0), texel(x0 + 1, y0), x - x0);
    auto bottom = glm::mix(texel(x0, y0 + 1), texel(x0 + 1, y0 + 1), x - x0);
    return glm::mix(top, bottom, y - y0);
}

// For V equal to N, reflect V about each GGX half vector. Store the local light direction and its cosine weight.
auto reflectionSamples(float roughness) -> std::vector<glm::vec3> {
    constexpr uint32_t count = 256;
    float alpha = roughness * roughness;
    std::vector<glm::vec3> samples;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t reversed = 0;
        for (uint32_t bit = 0; bit < 8; bit++) {
            reversed = (reversed << 1) | ((i >> bit) & 1u);
        }
        float phi = 2.0f * pi * (float) i / count;
        float xi = ((float) reversed + 0.5f) / count;
        float cosSquared = (1.0f - xi) / (1.0f + (alpha * alpha - 1.0f) * xi);
        float z = 2.0f * cosSquared - 1.0f;
        if (z > 0.0f) {
            float radius = std::sqrt(std::max(0.0f, 1.0f - z * z));
            samples.emplace_back(radius * std::cos(phi), radius * std::sin(phi), z);
        }
    }
    return samples;
}

auto specularSky(std::span<const float> rgb, int width, int height) -> std::vector<std::byte> {
    constexpr int baseWidth = 512;
    constexpr int baseHeight = 256;
    // The last level keeps eight longitude samples and four latitude samples so a rough surface still reflects a direction.
    constexpr int levels = 7;
    std::vector<std::byte> bytes(packedTextureLevelsSize(baseWidth, baseHeight, levels));
    std::vector<float> base(baseWidth * baseHeight * 3);
    int columns = std::max(1, (width + baseWidth - 1) / baseWidth);
    int rows = std::max(1, (height + baseHeight - 1) / baseHeight);
    size_t offset = 0;
    for (int y = 0; y < baseHeight; y++) {
        for (int x = 0; x < baseWidth; x++) {
            glm::vec3 sum(0.0f);
            for (int j = 0; j < rows; j++) {
                for (int i = 0; i < columns; i++) {
                    float u = (x + (i + 0.5f) / columns) / baseWidth;
                    float v = (y + (j + 0.5f) / rows) / baseHeight;
                    sum += skySample(rgb, width, height, u, v);
                }
            }
            auto value = sum / (float) (rows * columns);
            size_t index = (size_t) (y * baseWidth + x) * 3;
            for (int c = 0; c < 3; c++) {
                base[index + c] = value[c];
            }
            auto packed = encodeRgb9e5(value.x, value.y, value.z);
            std::memcpy(bytes.data() + offset, &packed, 4);
            offset += 4;
        }
    }
    for (int level = 1; level < levels; level++) {
        auto samples = reflectionSamples((float) level / (levels - 1));
        int w = baseWidth >> level;
        int h = baseHeight >> level;
        for (int y = 0; y < h; y++) {
            float theta = pi * (y + 0.5f) / h;
            for (int x = 0; x < w; x++) {
                float phi = pi - 2.0f * pi * (x + 0.5f) / w;
                glm::vec3 n(std::sin(theta) * std::sin(phi), -std::sin(theta) * std::cos(phi), std::cos(theta));
                glm::vec3 tangent(std::cos(phi), std::sin(phi), 0.0f);
                glm::vec3 bitangent = glm::cross(n, tangent);
                glm::vec3 sum(0.0f);
                float weight = 0.0f;
                for (auto sample : samples) {
                    auto l = sample.x * tangent + sample.y * bitangent + sample.z * n;
                    float u = (pi - std::atan2(l.x, -l.y)) / (2.0f * pi);
                    float v = std::acos(std::clamp(l.z, -1.0f, 1.0f)) / pi;
                    sum += sample.z * skySample(base, baseWidth, baseHeight, u, v);
                    weight += sample.z;
                }
                auto value = sum / weight;
                auto packed = encodeRgb9e5(value.x, value.y, value.z);
                std::memcpy(bytes.data() + offset, &packed, 4);
                offset += 4;
            }
        }
    }
    return writePackedTexture(PackedTextureFormat::Rgb9e5, baseWidth, baseHeight, levels, bytes);
}

auto packExr(const std::vector<std::byte>& source, const std::string& name, bool specular) -> std::expected<std::vector<std::byte>, std::string> {
    float* rgba = nullptr;
    int width = 0;
    int height = 0;
    const char* error = nullptr;
    if (LoadEXRFromMemory(&rgba, &width, &height, (const unsigned char*) source.data(), source.size(), &error) != TINYEXR_SUCCESS) {
        std::string message = error != nullptr ? error : "unknown error";
        FreeEXRErrorMessage(error);
        return std::unexpected(std::format("cannot decode {}: {}", name, message));
    }
    auto texels = (size_t) width * (size_t) height;
    std::vector<float> rgb(texels * 3);
    for (size_t i = 0; i < texels; i++) {
        for (size_t c = 0; c < 3; c++) {
            rgb[(i * 3) + c] = std::isfinite(rgba[(i * 4) + c]) ? std::max(0.0f, rgba[(i * 4) + c]) : 0.0f;
        }
    }
    std::free(rgba);
    if (specular) {
        return specularSky(rgb, width, height);
    }
    std::vector<std::byte> level(texels * 4);
    for (size_t i = 0; i < texels; i++) {
        auto texel = encodeRgb9e5(rgb[i * 3], rgb[(i * 3) + 1], rgb[(i * 3) + 2]);
        std::memcpy(&level[i * 4], &texel, 4);
    }
    auto irradiance = latLongIrradiance(rgb, (uint32_t) width, (uint32_t) height);
    return writePackedTexture(PackedTextureFormat::Rgb9e5, (uint32_t) width, (uint32_t) height, 1, level, irradiance);
}

} // namespace

auto main(int argc, char** argv) -> int {
    // A packer runs for milliseconds: Tracy only when NGEN_TRACY=1 asks (its start-up alone takes 200 ms).
    profile::startTracyIfAsked();
    profile::registerThread("Main");
    PROFILE_ZONE("PackerMain", Assets);
    auto args = parsePackerArgs(argc, argv);
    if (!args) {
        std::println(stderr, "ngen-packer-exr: {}", args.error());
        return 2;
    }
    auto source = readPackerFile(args->source);
    if (!source) {
        std::println(stderr, "ngen-packer-exr: {}", source.error());
        return 1;
    }
    auto packed = packExr(*source, args->source, args->asset.ends_with("#specular"));
    if (!packed) {
        std::println(stderr, "ngen-packer-exr: {}", packed.error());
        return 1;
    }

    std::ofstream out(args->out, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(packed->data()), (std::streamsize) packed->size());
    if (!out) {
        std::println(stderr, "ngen-packer-exr: cannot write {}", args->out);
        return 1;
    }
    std::ofstream depfile(args->depfile, std::ios::trunc);
    depfile << depfileEscape(args->out) << ": " << depfileEscape(args->source) << '\n';
    if (!depfile) {
        std::println(stderr, "ngen-packer-exr: cannot write {}", args->depfile);
        return 1;
    }
    return 0;
}
