#include "tabrequest.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_map>

namespace {

// The tab asked for per window, lowered. The UI draws on the main thread only, as the requests come from its RPC handlers.
auto requests() -> std::unordered_map<std::string, std::string>& {
    static std::unordered_map<std::string, std::string> byWindow;
    return byWindow;
}

auto lowered(std::string_view text) -> std::string {
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return (char) std::tolower(c); });
    return out;
}

} // namespace

auto requestTab(std::string_view window, std::string_view tab) -> void {
    requests()[std::string(window)] = lowered(tab);
}

auto tabFlags(std::string_view window, std::string_view label) -> ImGuiTabItemFlags {
    auto& byWindow = requests();
    auto it = byWindow.find(std::string(window));
    if (it == byWindow.end() || it->second != lowered(label)) {
        return ImGuiTabItemFlags_None;
    }
    byWindow.erase(it);
    return ImGuiTabItemFlags_SetSelected;
}
