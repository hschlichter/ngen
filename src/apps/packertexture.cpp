// The texture packer writes only the requested mip chain.

#include "mipchain.h"
#include "packedtexture.h"
#include "packer.h"
#include "profile.h"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <array>
#include <cstddef>
#include <expected>
#include <format>
#include <fstream>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

auto packImage(const std::vector<std::byte>& source, const PackerArgs& args) -> std::expected<void, std::string> {
    auto filter = MipFilter::Srgb;
    if (auto hash = args.asset.find('#'); hash != std::string::npos) {
        auto form = args.asset.substr(hash + 1);
        if (form == "raw") {
            filter = MipFilter::Raw;
        } else if (form == "raw-normal") {
            filter = MipFilter::Normal;
        } else {
            return std::unexpected(std::format("unknown texture form: {}", form));
        }
    }
    int width = 0;
    int height = 0;
    int channels = 0;
    auto* pixels = stbi_load_from_memory((const stbi_uc*) source.data(), (int) source.size(), &width, &height, &channels, 4);
    if (pixels == nullptr) {
        return std::unexpected(std::format("cannot decode {}: {}", args.source, stbi_failure_reason()));
    }
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> storage(pixels, stbi_image_free);
    auto level0 = std::span<const uint8_t>(pixels, (size_t) width * (size_t) height * 4);
    auto mipLevels = mipLevelCount(width, height);
    auto chain = buildMipChain(width, height, level0, filter);
    auto levels = packMipChain(level0, chain);
    auto format = filter == MipFilter::Srgb ? PackedTextureFormat::Rgba8Srgb : PackedTextureFormat::Rgba8Unorm;
    return writePackerFile(args.out, writePackedTexture(format, width, height, mipLevels, levels));
}

auto checkMipFilters() -> bool {
    constexpr std::array<uint8_t, 8> opposite = {0, 0, 0, 0, 255, 255, 255, 255};
    constexpr std::array<uint8_t, 8> ties = {10, 11, 12, 0, 11, 12, 13, 0};
    constexpr std::array<uint8_t, 8> tilted = {255, 127, 128, 40, 128, 128, 255, 80};
    auto check = [](const auto& pixels, MipFilter filter, const std::vector<uint8_t>& expected) {
        auto chain = buildMipChain(2, 1, pixels, filter);
        return chain.size() == 1 && chain.front().pixels == expected;
    };
    return check(opposite, MipFilter::Srgb, {188, 188, 188, 128}) &&
           check(opposite, MipFilter::Raw, {128, 128, 128, 128}) &&
           check(ties, MipFilter::Raw, {10, 12, 12, 0}) &&
           check(opposite, MipFilter::Normal, {128, 128, 255, 128}) &&
           check(tilted, MipFilter::Normal, {218, 128, 218, 60});
}

} // namespace

auto main(int argc, char** argv) -> int {
    // A packer runs for milliseconds: Tracy only when NGEN_TRACY=1 asks (its start-up alone takes 200 ms).
    profile::startTracyIfAsked();
    profile::registerThread("Main");
    PROFILE_ZONE("PackerMain", Assets);
    if (argc == 2 && std::string_view(argv[1]) == "--self-test") {
        if (!checkMipFilters()) {
            std::println(stderr, "The texture packer self-test failed.");
            return 1;
        }
        return 0;
    }
    auto args = parsePackerArgs(argc, argv);
    if (!args) {
        std::println(stderr, "ngen-packer-texture: {}", args.error());
        return 2;
    }
    auto source = readPackerFile(args->source);
    if (!source) {
        std::println(stderr, "ngen-packer-texture: {}", source.error());
        return 1;
    }
    auto packed = packImage(*source, *args);
    if (!packed) {
        std::println(stderr, "ngen-packer-texture: {}", packed.error());
        return 1;
    }

    std::ofstream depfile(args->depfile, std::ios::trunc);
    depfile << depfileEscape(args->out) << ": " << depfileEscape(args->source) << '\n';
    if (!depfile) {
        std::println(stderr, "ngen-packer-texture: cannot write {}", args->depfile);
        return 1;
    }
    return 0;
}
