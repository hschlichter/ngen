#pragma once

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>

#include <functional>
#include <string>
#include <vector>

// What the USD packer and ngen-scanner-usd both read of a USD layer with Sdf, from the layer alone. Built as C++20, as OpenUSD's headers
// require.

// The layer's metadata the engine reads, as authored.
struct UsdLayerHeader {
    std::string upAxis;         // empty when not authored
    double metersPerUnit = 0.0; // 0 when not authored
    std::string defaultPrim;
    std::vector<std::string> sublayers; // as authored, strongest first
};

auto readLayerHeader(const pxr::SdfLayerRefPtr& layer) -> UsdLayerHeader;

// An asset path a file authors, to an asset id: anchored to the file's folder, '\' read as a separator (assets authored on Windows write
// @textures\brick.png@). Empty when it doesn't resolve to a path below the asset server's directory.
auto resolveAssetId(const std::string& assetPath, const std::string& fileId) -> std::string;

// Every prim spec at and under `spec`, variant contents included.
auto forEachSpec(const pxr::SdfPrimSpecHandle& spec, const std::function<void(const pxr::SdfPrimSpecHandle&)>& visit) -> void;

// Ends a program that read USD, once what it writes is written. OpenUSD destroys a stage's data on worker threads after the stage is gone;
// returning from main runs static destructors while those tasks may still run, which now and then aborts ("pure virtual method called")
// after the work succeeded. Leaving with _Exit skips that teardown; stdout and stderr are flushed first.
[[noreturn]] auto exitWithoutUsdTeardown(int code) -> void;
