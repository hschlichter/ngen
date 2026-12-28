#include "usdlayer.h"

#include "assetid.h"

#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/variantSetSpec.h>
#include <pxr/usd/sdf/variantSpec.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>

PXR_NAMESPACE_USING_DIRECTIVE

auto readLayerHeader(const SdfLayerRefPtr& layer) -> UsdLayerHeader {
    UsdLayerHeader header;
    auto pseudoRoot = layer->GetPseudoRoot();
    if (pseudoRoot->HasInfo(TfToken("upAxis"))) {
        auto upAxis = pseudoRoot->GetInfo(TfToken("upAxis"));
        if (upAxis.IsHolding<TfToken>()) {
            header.upAxis = upAxis.UncheckedGet<TfToken>().GetString();
        }
    }
    if (pseudoRoot->HasInfo(TfToken("metersPerUnit"))) {
        auto meters = pseudoRoot->GetInfo(TfToken("metersPerUnit"));
        if (meters.IsHolding<double>()) {
            header.metersPerUnit = meters.UncheckedGet<double>();
        }
    }
    header.defaultPrim = layer->GetDefaultPrim().GetString();
    for (const std::string sublayer : layer->GetSubLayerPaths()) {
        header.sublayers.push_back(sublayer);
    }
    return header;
}

auto resolveAssetId(const std::string& assetPath, const std::string& fileId) -> std::string {
    if (assetPath.empty()) {
        return {};
    }
    auto normalized = TfStringReplace(assetPath, "\\", "/");
    return assetIdForPath(std::filesystem::path(normalized), std::filesystem::path(fileId).parent_path());
}

auto forEachSpec(const SdfPrimSpecHandle& spec, const std::function<void(const SdfPrimSpecHandle&)>& visit) -> void {
    visit(spec);
    for (const auto& child : spec->GetNameChildren()) {
        forEachSpec(child, visit);
    }
    for (const auto& entry : spec->GetVariantSets()) {
        SdfVariantSetSpecHandle set = entry.second;
        for (const auto& variant : set->GetVariantList()) {
            if (variant->GetPrimSpec()) {
                forEachSpec(variant->GetPrimSpec(), visit);
            }
        }
    }
}

auto exitWithoutUsdTeardown(int code) -> void {
    std::fflush(stdout);
    std::fflush(stderr);
    std::_Exit(code);
}
