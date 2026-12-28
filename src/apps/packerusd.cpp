// ngen-packer-usd: packs one USD file (.usda, .usdc, .usd) into a layer pack, the opinions the file authors, and writes each mesh and
// material the file defines as a sub-asset, "<asset>#<prim path>" (src/asset/README.md).

#include "packer.h"
#include "profile.h"
#include "scenepack.h"
#include "usdlayer.h"
#include "usdpacker.h"

#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <print>

auto main(int argc, char** argv) -> int {
    // A packer runs for milliseconds: Tracy only when NGEN_TRACY=1 asks (its start-up alone takes 200 ms).
    profile::startTracyIfAsked();
    profile::registerThread("Main");
    PROFILE_ZONE("PackerMain", Assets);
    auto args = parsePackerArgs(argc, argv);
    if (!args) {
        std::println(stderr, "ngen-packer-usd: {}", args.error());
        return 2;
    }

    auto result = packUsdFile(args->asset, args->source);
    if (!result.error.empty()) {
        std::println(stderr, "{}", result.error);
        exitWithoutUsdTeardown(1);
    }

    clearSubAssets(args->out);
    std::vector<std::pair<std::string, std::string>> outputs;
    auto writeSubAsset = [&](const std::string& primPath, const std::vector<std::byte>& bytes) -> bool {
        auto file = subAssetPath(args->out, primPath);
        auto written = writePackerFile(file, bytes);
        if (!written) {
            std::println(stderr, "{}", written.error());
            return false;
        }
        outputs.emplace_back(args->asset + "#" + primPath, file);
        return true;
    };
    for (const auto& [primPath, mesh] : result.meshes) {
        if (!writeSubAsset(primPath, writeMeshPack(mesh))) {
            exitWithoutUsdTeardown(1);
        }
    }
    for (const auto& [primPath, material] : result.materials) {
        if (!writeSubAsset(primPath, writeMaterialPack(material))) {
            exitWithoutUsdTeardown(1);
        }
    }
    if (auto listed = writeSubAssets(args->out, outputs); !listed) {
        std::println(stderr, "{}", listed.error());
        exitWithoutUsdTeardown(1);
    }
    if (auto written = writePackerFile(args->out, writeLayerPack(result.layer)); !written) {
        std::println(stderr, "{}", written.error());
        exitWithoutUsdTeardown(1);
    }

    // The file is the only input: nothing from another file is read.
    std::ofstream depfile(args->depfile, std::ios::trunc);
    depfile << depfileEscape(args->out) << ": " << depfileEscape(args->source) << '\n';
    depfile.close();
    if (!depfile) {
        std::println(stderr, "cannot write {}", args->depfile);
        exitWithoutUsdTeardown(1);
    }

    // Warnings on stdout: the asset server shows them in its log; the pack keeps them too.
    for (const auto& warning : result.layer.warnings) {
        if (warning.path.empty()) {
            std::println("{}", warning.text);
        } else {
            std::println("{}: {}", warning.path, warning.text);
        }
    }
    exitWithoutUsdTeardown(0);
}
