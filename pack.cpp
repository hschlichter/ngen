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
    // Images become engine-ready textures: RGBA8 sRGB with the full mip chain, decoded and mip-mapped once, here.
    rules.push_back(PackRule{
        .name = "texture",
        .extensions = {".png", ".jpg", ".jpeg"},
        .packer = "ngen-packer-texture",
        .params = {},
        .version = 2,
    });
    // OpenEXR images (a dome light's lat-long sky) become HDR textures, Rgb9e5, packed with the irradiance they cast.
    rules.push_back(PackRule{
        .name = "exr",
        .extensions = {".exr"},
        .packer = "ngen-packer-exr",
        .params = {},
        .version = 1,
    });
    // USD files become scene packs, one job per file: the opinions the file authors as a layer pack, and each mesh and material
    // it defines as its own asset, "<file>#<prim path>". clusterLod: on gives every mesh a cluster DAG (cluster LOD), off packs flat
    // meshlets. Off until the renderer selects clusters: it draws every meshlet of a submesh, so on would draw every depth at once.
    rules.push_back(PackRule{
        .name = "usd",
        .extensions = {".usda", ".usdc", ".usd"},
        .packer = "ngen-packer-usd",
        .params = {{"clusterLod", "off"}},
        .version = 12,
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
