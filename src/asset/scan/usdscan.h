#pragma once

#include "usdfacts.h"

#include <string>

// Reads a USD layer's facts with OpenUSD's Sdf: the layer alone, no stage, nothing it names opened. Built as C++20, as OpenUSD's headers
// require; its interface is plain data.

struct UsdScanResult {
    std::string error; // set when the file can't be opened as a USD layer
    UsdFacts facts;
};

// `assetId` is the file's asset id, relative to the working directory; the asset paths it authors are resolved against its folder.
auto scanUsdLayer(const std::string& assetId) -> UsdScanResult;

// Call once, before the first scan: OpenUSD works on this thread alone (reading a layer on many threads costs eight times the CPU for
// half the time, and the asset server runs the scanner beside its packers), and its warnings are kept for the layer being read instead
// of printed.
auto startUsdScan() -> void;
