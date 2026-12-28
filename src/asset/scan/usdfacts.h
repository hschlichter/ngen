#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

// What a USD layer says about itself, read from the layer alone (Sdf: no stage, no composition): ngen-scanner-usd reads it, the asset
// server's scanner keeps it in the asset catalog. Asset paths are asset ids, resolved against the layer's folder as the USD packer resolves
// them, or the path as authored when it doesn't resolve to a file below the asset server's directory. See src/asset/README.md.
struct UsdFacts {
    std::string doc;
    std::string defaultPrim;
    // Authored on the default prim in this layer: component, assembly, group, subcomponent, or empty. Not what composition gives it.
    std::string kind;
    std::string upAxis;
    double metersPerUnit = 0.0; // 0 when the layer doesn't author it
    std::vector<std::string> sublayers;
    std::vector<std::string> references; // every file a prim spec references, in a variant too; each once, sorted
    std::vector<std::string> payloads;
    std::vector<std::string> warnings; // what OpenUSD warned of while reading the layer
};

inline auto usdFactsJson(const UsdFacts& facts) -> nlohmann::json {
    auto json = nlohmann::json{
        {"doc", facts.doc},
        {"defaultPrim", facts.defaultPrim},
        {"kind", facts.kind},
        {"upAxis", facts.upAxis},
        {"metersPerUnit", facts.metersPerUnit},
        {"sublayers", facts.sublayers},
        {"references", facts.references},
        {"payloads", facts.payloads},
    };
    if (!facts.warnings.empty()) {
        json["warnings"] = facts.warnings;
    }
    return json;
}

// The facts in a JSON object as usdFactsJson writes it; a missing or mistyped field is left empty.
inline auto usdFactsFromJson(const nlohmann::json& json) -> UsdFacts {
    UsdFacts facts;
    auto text = [&](const char* name) -> std::string {
        if (json.contains(name) && json[name].is_string()) {
            return json[name].get<std::string>();
        }
        return {};
    };
    auto list = [&](const char* name) -> std::vector<std::string> {
        std::vector<std::string> values;
        if (!json.contains(name) || !json[name].is_array()) {
            return values;
        }
        for (const auto& value : json[name]) {
            if (value.is_string()) {
                values.push_back(value.get<std::string>());
            }
        }
        return values;
    };
    facts.doc = text("doc");
    facts.defaultPrim = text("defaultPrim");
    facts.kind = text("kind");
    facts.upAxis = text("upAxis");
    if (json.contains("metersPerUnit") && json["metersPerUnit"].is_number()) {
        facts.metersPerUnit = json["metersPerUnit"].get<double>();
    }
    facts.sublayers = list("sublayers");
    facts.references = list("references");
    facts.payloads = list("payloads");
    facts.warnings = list("warnings");
    return facts;
}
