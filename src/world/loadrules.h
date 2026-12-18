#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>

// Which payloads load, as UsdStageLoadRules decides it: rules by prim path, the most specific one at or above a prim deciding, and an open
// policy for prims no rule covers. Header-only, and C++20, so ngen-usdcheck (built against OpenUSD's headers) decides with the same code
// as the composer. See src/world/README.md, "Loading".

enum class LoadRule : uint8_t {
    All,  // the prim and its descendants load
    Only, // the prim loads, its descendants don't
    None, // the prim doesn't load
};

enum class LoadPolicy : uint8_t {
    LoadAll,  // a prim no rule covers loads (UsdStage::LoadAll)
    LoadNone, // a prim no rule covers doesn't (UsdStage::LoadNone)
};

struct LoadRules {
    LoadPolicy policy = LoadPolicy::LoadAll;
    std::map<std::string, LoadRule> rules; // by prim path

    // Whether the payloads on the prim at `path` load: UsdStageLoadRules::IsLoaded, through GetEffectiveRuleForPath. The closest rule at or
    // above the prim decides: All loads; Only loads the prim it names and no descendant. A prim it doesn't load still loads when a rule below
    // it loads something (All or Only), so that what is below can be reached.
    auto loads(const std::string& path) const -> bool {
        auto closest = closestRule(path);
        if (!closest) {
            return true;
        }
        if (closest->second == LoadRule::All) {
            return true;
        }
        if (closest->second == LoadRule::Only && closest->first == path) {
            return true;
        }
        return loadsBelow(path);
    }

    // Whether the descendants of the prim at `path` load when no rule names one of them: inside an instance, where the engine applies no
    // rule of its own. The closest rule at or above the prim decides: none or All loads them; Only or None doesn't.
    auto descendantsLoad(const std::string& path) const -> bool {
        auto closest = closestRule(path);
        if (!closest) {
            return true;
        }
        return closest->second == LoadRule::All;
    }

    auto operator==(const LoadRules&) const -> bool = default;

private:
    static auto parentOf(const std::string& path) -> std::string {
        auto slash = path.rfind('/');
        if (slash == 0 || slash == std::string::npos) {
            return "/";
        }
        return path.substr(0, slash);
    }

    // The most specific rule at or above the prim, the open policy's LoadNone counting as a None rule on "/"; nullopt when nothing covers it.
    auto closestRule(const std::string& path) const -> std::optional<std::pair<std::string, LoadRule>> {
        std::string at = path;
        while (true) {
            if (auto it = rules.find(at); it != rules.end()) {
                return *it;
            }
            if (at == "/") {
                break;
            }
            at = parentOf(at);
        }
        if (policy == LoadPolicy::LoadNone) {
            return std::pair<std::string, LoadRule>("/", LoadRule::None);
        }
        return std::nullopt;
    }

    // A rule strictly below the prim that loads something.
    auto loadsBelow(const std::string& path) const -> bool {
        std::string prefix = path == "/" ? std::string("/") : path + "/";
        for (auto it = rules.lower_bound(prefix); it != rules.end() && it->first.starts_with(prefix); ++it) {
            if (it->first != path && it->second != LoadRule::None) {
                return true;
            }
        }
        return false;
    }
};
