// The project's pack rules: which file extensions can be packed, and the packer program that packs each.
// Compiled into ngen-asset-server (src/asset/README.md). Any file with one of these extensions can be
// requested; no asset is listed here.

#include "packrule.h"

auto packRules(const std::string& config) -> std::vector<PackRule> {
    std::vector<PackRule> rules;
    // Shader parameters follow the configuration the way compiler flags do: debug keeps source-level debug
    // info and no optimisation, release optimises and keeps debug info, gamerelease optimises only.
    rules.push_back(PackRule{
        .name = "shader",
        .extensions = {".vert", ".frag", ".comp", ".geom", ".task", ".mesh"},
        .packer = "ngen-packer-shader",
        .params = {
            {"optimize", config == "debug" ? "0" : "1"},
            {"debug_info", config == "gamerelease" ? "0" : "1"},
        },
        .version = 3,
    });
    // The texture packer writes only the requested mip chain.
    rules.push_back(PackRule{
        .name = "texture",
        .extensions = {".png", ".jpg", ".jpeg"},
        .packer = "ngen-packer-texture",
        .params = {},
        .version = 4,
        .forms = {"raw", "raw-normal"},
    });
    // OpenEXR images (a dome light's lat-long sky) become HDR textures, Rgb9e5, packed with the irradiance they cast.
    rules.push_back(PackRule{
        .name = "exr",
        .extensions = {".exr"},
        .packer = "ngen-packer-exr",
        .params = {},
        .version = 2,
        .forms = {"specular"},
    });
    // USD files become scene packs, one job per file: the opinions the file authors as a layer pack, and each mesh and material
    // it defines as its own asset, "<file>#<prim path>".
    rules.push_back(PackRule{
        .name = "usd",
        .extensions = {".usda", ".usdc", ".usd"},
        .packer = "ngen-packer-usd",
        .params = {},
        .version = 16,
    });
    // Assets the engine still reads in their source format, until a packer for their engine-ready format exists: the packed
    // asset is the source's bytes.
    rules.push_back(PackRule{
        .name = "copy",
        .extensions = {".hdr"},
        .packer = "ngen-packer-copy",
        .params = {},
        .version = 1,
    });
    return rules;
}

// The directories the asset scanner lists, every file under them with its type from the rules above, and the facts of each USD layer,
// read without packing it. Paths are relative to the asset server's working directory, as asset ids are.
auto scanRoots(const std::string& config) -> ScanRoots {
    (void) config;
    return ScanRoots{
        .roots = {"assets"},
        .exclude = {},
    };
}
