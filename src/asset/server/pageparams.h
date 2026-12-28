#pragma once

#include "rpcprotocol.h"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <format>
#include <string>
#include <string_view>

// A page of a list a method answers (asset.cache, asset.catalog): `offset` and `limit` from its params, each optional, the limit at most
// mostPageLimit.
struct PageRange {
    size_t offset = 0;
    size_t limit = 0;
};

constexpr size_t defaultPageLimit = 500;
constexpr size_t mostPageLimit = 5000;

inline auto pageRange(const rpc::Json& params, std::string_view method) -> std::expected<PageRange, std::string> {
    for (const char* name : {"offset", "limit"}) {
        if (params.contains(name) && !params[name].is_number_unsigned()) {
            return std::unexpected(std::format("{}'s \"{}\" is a number, 0 or more", method, name));
        }
    }
    return PageRange{
        .offset = params.value("offset", (size_t) 0),
        .limit = std::min(params.value("limit", defaultPageLimit), mostPageLimit),
    };
}
