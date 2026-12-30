#pragma once

#include "scenepack.h"

#include <utility>

// The pack dump and the view expose the same authored values. An interface input can override the default at each use.
template <typename Json>
auto materialPackJson(const MaterialPack& pack) -> Json {
    auto describe = [](const PackMaterialValue& field) {
        Json value = {{"type", field.value.typeName}};
        if (!field.value.numbers.empty()) {
            value["value"] = field.value.numbers.size() == 1 ? Json(field.value.numbers.front()) : Json(field.value.numbers);
        } else if (!field.value.strings.empty()) {
            value["value"] = field.value.strings.size() == 1 ? Json(field.value.strings.front()) : Json(field.value.strings);
        }
        if (!field.interfaceInput.empty()) {
            value["interface"] = field.interfaceInput;
        }
        return value;
    };
    auto inputs = Json::object();
    for (const auto& input : pack.inputs) {
        auto value = describe(input.source);
        if (auto id = materialTextureId(input); !id.empty()) {
            value["textureId"] = id;
        }
        if (!input.output.empty()) {
            value["output"] = input.output;
            value["channel"] = input.channel;
        }
        for (const auto& field : input.parameters) {
            value["parameters"][field.name] = describe(field);
        }
        if (auto message = input.message(); !message.empty()) {
            value["diagnostic"] = message;
        }
        inputs[input.source.name] = std::move(value);
    }
    return {{"kind", "material"}, {"inputs", std::move(inputs)}};
}
