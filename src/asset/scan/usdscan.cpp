#include "usdscan.h"

#include "usdlayer.h"

#include <pxr/base/tf/diagnosticMgr.h>
#include <pxr/base/tf/errorMark.h>
#include <pxr/base/work/threadLimits.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/sdf/payload.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/reference.h>

#include <algorithm>
#include <format>
#include <set>

PXR_NAMESPACE_USING_DIRECTIVE

namespace {

// The messages OpenUSD issues while a layer is read, kept for its facts instead of printed.
class KeptDiagnostics : public TfDiagnosticMgr::Delegate {
public:
    void IssueStatus(const TfStatus& status) override {
        (void) status;
    }
    void IssueWarning(const TfWarning& warning) override {
        messages.push_back(warning.GetCommentary());
    }
    void IssueError(const TfError& error) override {
        messages.push_back(error.GetCommentary());
    }
    void IssueFatalError(const TfCallContext& context, const std::string& message) override {
        (void) context;
        messages.push_back(message);
    }

    std::vector<std::string> messages;
};

auto kept() -> KeptDiagnostics& {
    static KeptDiagnostics diagnostics;
    return diagnostics;
}

// An asset path as the layer authors it, as an asset id; as authored when it doesn't resolve below the working directory.
auto resolvedOrAuthored(const std::string& assetPath, const std::string& layerId) -> std::string {
    auto id = resolveAssetId(assetPath, layerId);
    return id.empty() ? assetPath : id;
}

auto sortedList(const std::set<std::string>& values) -> std::vector<std::string> {
    return {values.begin(), values.end()};
}

} // namespace

auto startUsdScan() -> void {
    WorkSetConcurrencyLimit(1);
    TfDiagnosticMgr::GetInstance().SetQuiet(true);
    TfDiagnosticMgr::GetInstance().AddDelegate(&kept());
}

auto scanUsdLayer(const std::string& assetId) -> UsdScanResult {
    UsdScanResult result;
    kept().messages.clear();
    TfErrorMark mark;
    auto layer = SdfLayer::FindOrOpen(assetId);
    std::vector<std::string> errors;
    for (auto it = mark.GetBegin(); it != mark.GetEnd(); ++it) {
        errors.push_back(it->GetCommentary());
    }
    mark.Clear();
    if (!layer) {
        result.error = errors.empty() ? std::format("cannot open {} as a USD layer", assetId) : errors.front();
        return result;
    }
    auto& facts = result.facts;
    auto header = readLayerHeader(layer);
    facts.doc = layer->GetDocumentation();
    facts.defaultPrim = header.defaultPrim;
    facts.upAxis = header.upAxis;
    facts.metersPerUnit = header.metersPerUnit;
    if (!facts.defaultPrim.empty()) {
        auto defaultPrim = layer->GetPrimAtPath(SdfPath::AbsoluteRootPath().AppendChild(layer->GetDefaultPrim()));
        if (defaultPrim) {
            facts.kind = defaultPrim->GetKind().GetString();
        }
    }
    for (const auto& sublayer : header.sublayers) {
        facts.sublayers.push_back(resolvedOrAuthored(sublayer, assetId));
    }
    std::set<std::string> references;
    std::set<std::string> payloads;
    for (const auto& root : layer->GetRootPrims()) {
        forEachSpec(root, [&](const SdfPrimSpecHandle& spec) {
            for (const auto& reference : spec->GetReferenceList().GetAppliedItems()) {
                if (!reference.GetAssetPath().empty()) {
                    references.insert(resolvedOrAuthored(reference.GetAssetPath(), assetId));
                }
            }
            for (const auto& payload : spec->GetPayloadList().GetAppliedItems()) {
                if (!payload.GetAssetPath().empty()) {
                    payloads.insert(resolvedOrAuthored(payload.GetAssetPath(), assetId));
                }
            }
        });
    }
    facts.references = sortedList(references);
    facts.payloads = sortedList(payloads);
    facts.warnings = errors;
    facts.warnings.insert(facts.warnings.end(), kept().messages.begin(), kept().messages.end());
    kept().messages.clear();
    return result;
}
