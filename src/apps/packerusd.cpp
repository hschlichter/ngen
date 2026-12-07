// ngen-packer-usd: packs one USD file (.usda, .usdc, .usd) into a layer pack, the opinions the file authors, and writes each mesh and
// material the file defines as a sub-asset, "<asset>#<prim path>" (src/asset/README.md).

#include "packer.h"
#include "profile.h"
#include "scenepack.h"
#include "usdpacker.h"

#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <print>

namespace {

// Ends the process once its files are written. OpenUSD destroys a stage's data on worker threads after the stage is gone; returning
// from main runs static destructors while those tasks may still run, which now and then aborts ("pure virtual method called") after
// the pack succeeded. Leaving with _Exit skips that teardown.
[[noreturn]] auto finish(int code) -> void {
    std::fflush(stdout);
    std::fflush(stderr);
    std::_Exit(code);
}

// A JSON string literal: the asset id and prim path need their quotes and backslashes escaped.
auto jsonString(const std::string& text) -> std::string {
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if ((unsigned char) c < 0x20) {
            out += std::format("\\u{:04x}", (unsigned) (unsigned char) c);
        } else {
            out += c;
        }
    }
    out += '"';
    return out;
}

// One mesh's cluster DAG as a log event line, which the asset server logs as the event ClusterLodBuilt (src/asset/README.md, "Packers").
auto printClusterLodBuilt(const std::string& meshId, const ClusterLodStats& stats) -> void {
    uint32_t clusters = 0;
    std::string perDepth;
    for (auto count : stats.clustersPerDepth) {
        clusters += count;
        perDepth += perDepth.empty() ? std::format("{}", count) : std::format(" {}", count);
    }
    uint64_t trianglesFinest = stats.trianglesPerDepth.empty() ? 0 : stats.trianglesPerDepth.front();
    uint64_t trianglesCoarsest = stats.trianglesPerDepth.empty() ? 0 : stats.trianglesPerDepth.back();
    auto text = std::format("{}: {} depths, {} clusters ({} per depth), {} triangles at depth 0, {} at the coarsest, {:.1f} ms",
                            meshId,
                            stats.depths,
                            clusters,
                            perDepth,
                            trianglesFinest,
                            trianglesCoarsest,
                            stats.milliseconds);
    std::println(R"({{"event":"ClusterLodBuilt","text":{},"fields":{{"mesh":{},"submeshes":{},"depths":{},"clusters":{},"clustersPerDepth":{},"trianglesDepth0":{},"trianglesCoarsest":{},"groups":{},"terminalGroups":{},"ms":{:.3f}}}}})",
                 jsonString(text),
                 jsonString(meshId),
                 stats.submeshes,
                 stats.depths,
                 clusters,
                 jsonString(perDepth),
                 trianglesFinest,
                 trianglesCoarsest,
                 stats.groups,
                 stats.terminalGroups,
                 stats.milliseconds);
}

} // namespace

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

    // clusterLod=on|off (pack.cpp): a cluster DAG per mesh, or flat meshlets.
    UsdPackOptions options;
    auto clusterLod = args->param("clusterLod", "on");
    if (clusterLod != "on" && clusterLod != "off") {
        std::println(stderr, "ngen-packer-usd: clusterLod is {}; it takes on or off", clusterLod);
        return 2;
    }
    options.clusterLod = clusterLod == "on";

    auto result = packUsdFile(args->asset, args->source, options);
    if (!result.error.empty()) {
        std::println(stderr, "{}", result.error);
        finish(1);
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
            finish(1);
        }
    }
    for (const auto& [primPath, material] : result.materials) {
        if (!writeSubAsset(primPath, writeMaterialPack(material))) {
            finish(1);
        }
    }
    if (auto listed = writeSubAssets(args->out, outputs); !listed) {
        std::println(stderr, "{}", listed.error());
        finish(1);
    }
    if (auto written = writePackerFile(args->out, writeLayerPack(result.layer)); !written) {
        std::println(stderr, "{}", written.error());
        finish(1);
    }

    // The file is the only input: nothing from another file is read.
    std::ofstream depfile(args->depfile, std::ios::trunc);
    depfile << depfileEscape(args->out) << ": " << depfileEscape(args->source) << '\n';
    depfile.close();
    if (!depfile) {
        std::println(stderr, "cannot write {}", args->depfile);
        finish(1);
    }

    // Events and warnings on stdout: the asset server logs an event line as its event and shows the rest as warnings; the pack keeps the
    // warnings too.
    for (const auto& [primPath, stats] : result.clusterLod) {
        printClusterLodBuilt(args->asset + "#" + primPath, stats);
    }
    for (const auto& warning : result.layer.warnings) {
        if (warning.path.empty()) {
            std::println("{}", warning.text);
        } else {
            std::println("{}: {}", warning.path, warning.text);
        }
    }
    finish(0);
}
