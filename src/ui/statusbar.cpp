#include "statusbar.h"

#include "assetclient.h"
#include "drawlists.h"
#include "rhidevice.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>

#include <cstdio>
#include <format>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

// The process's resident set, from /proc/self/statm (pages).
auto residentBytes() -> uint64_t {
    std::ifstream statm("/proc/self/statm");
    uint64_t size = 0;
    uint64_t resident = 0;
    statm >> size >> resident;
    return resident * (uint64_t) sysconf(_SC_PAGESIZE);
}

auto bytesText(uint64_t bytes) -> std::string {
    char text[32];
    if (bytes >= 1024ull * 1024 * 1024) {
        std::snprintf(text, sizeof(text), "%.2f GB", (double) bytes / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ull * 1024) {
        std::snprintf(text, sizeof(text), "%.1f MB", (double) bytes / (1024.0 * 1024.0));
    } else {
        std::snprintf(text, sizeof(text), "%.1f KB", (double) bytes / 1024.0);
    }
    return text;
}

auto countText(uint64_t count) -> std::string {
    char text[32];
    if (count >= 1'000'000) {
        std::snprintf(text, sizeof(text), "%.2fM", (double) count / 1'000'000.0);
    } else if (count >= 1'000) {
        std::snprintf(text, sizeof(text), "%.1fK", (double) count / 1'000.0);
    } else {
        std::snprintf(text, sizeof(text), "%llu", (unsigned long long) count);
    }
    return text;
}

// A section of the bar: its text, a link to the window that shows it in full, and the tooltip that names it. Its id stays while its
// text changes each frame, so a click's press and release land on the same item.
struct Section {
    std::string text;
    const char* id = nullptr;
    const StatusBarLink* link = nullptr;
    const char* tooltip = nullptr;
    bool warn = false; // drawn in red: an asset failed
};

// The sections side by side, a separator between them; each a selectable the size of its text, highlighted while hovered.
auto drawSections(const std::vector<Section>& sections, const StatusBarLink*& clicked) -> void {
    for (size_t i = 0; i < sections.size(); i++) {
        const auto& section = sections[i];
        if (i > 0) {
            ImGui::SameLine();
            ImGui::TextDisabled("|");
            ImGui::SameLine();
        }
        if (section.warn) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.45f, 1.0f));
        }
        auto label = section.text + "###" + section.id;
        if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_None, ImGui::CalcTextSize(section.text.c_str()))) {
            clicked = section.link;
        }
        if (section.warn) {
            ImGui::PopStyleColor();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            ImGui::SetTooltip("%s", section.tooltip);
        }
    }
}

// How wide drawSections draws these sections.
auto sectionsWidth(const std::vector<Section>& sections) -> float {
    float spacing = ImGui::GetStyle().ItemSpacing.x;
    float width = 0.0f;
    for (size_t i = 0; i < sections.size(); i++) {
        if (i > 0) {
            width += spacing + ImGui::CalcTextSize("|").x + spacing;
        }
        width += ImGui::CalcTextSize(sections[i].text.c_str()).x;
    }
    return width;
}

} // namespace

auto drawStatusBar(const StatusBarData& data) -> const StatusBarLink* {
    static constexpr StatusBarLink performance = {.window = "performance", .title = "Performance"};
    static constexpr StatusBarLink culling = {.window = "culling", .title = "Culling"};
    static constexpr StatusBarLink camera = {.window = "camera", .title = "Camera"};
    static constexpr StatusBarLink memory = {.window = "memory", .title = "Memory"};
    static constexpr StatusBarLink assets = {.window = "assets", .title = "Assets"};

    auto flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
    auto height = ImGui::GetFrameHeight();
    if (!ImGui::BeginViewportSideBar("##StatusBar", ImGui::GetMainViewport(), ImGuiDir_Down, height, flags)) {
        ImGui::End();
        return nullptr;
    }
    const StatusBarLink* clicked = nullptr;
    if (ImGui::BeginMenuBar()) {
        char timings[128];
        if (data.gpuMs > 0.0) {
            std::snprintf(timings, sizeof(timings), "%.1f fps   %.2f ms   GPU %.2f ms", data.fps, data.frameMs, data.gpuMs);
        } else {
            std::snprintf(timings, sizeof(timings), "%.1f fps   %.2f ms   GPU -", data.fps, data.frameMs);
        }
        auto triangles = countText(data.trianglesDrawn) + " / " + countText(data.trianglesScene) + " tris";
        char speed[48];
        std::snprintf(speed, sizeof(speed), "camera %.1f m/s", data.cameraSpeed);

        std::vector<Section> left = {
            {.text = timings, .id = "timings", .link = &performance, .tooltip = "The Performance window (Ctrl+P): frame times, zones, budgets."},
            {.text = triangles, .id = "triangles", .link = &culling, .tooltip = "The Culling window: what instance and meshlet culling keep."},
            {.text = speed, .id = "camera", .link = &camera, .tooltip = "The Camera window (Ctrl+C): the pose, the modes, the debug camera."},
        };
        std::string assetText = "no asset server";
        if (data.assetsConnected) {
            char counts[256];
            std::snprintf(counts,
                          sizeof(counts),
                          "assets %llu requested  %llu packed  %llu cached  %llu failed  %llu in flight  %s",
                          (unsigned long long) data.assetsRequested,
                          (unsigned long long) data.assetsPacked,
                          (unsigned long long) data.assetsCached,
                          (unsigned long long) data.assetsFailed,
                          (unsigned long long) data.assetsInFlight,
                          bytesText(data.assetBytes).c_str());
            assetText = counts;
        }
        std::vector<Section> right = {
            {.text = "CPU " + bytesText(data.cpuMemoryBytes) + "   GPU " + bytesText(data.gpuMemoryBytes), .id = "memory", .link = &memory, .tooltip = "The Memory window: the device's heaps and the engine's allocations."},
            {.text = assetText, .id = "assets", .link = &assets, .tooltip = "The Assets window (Ctrl+A): every asset, its state and timings.", .warn = data.assetsFailed > 0},
        };

        drawSections(left, clicked);
        // The right-hand sections end at the bar's right edge, or follow the left-hand ones when the bar is too narrow for both (they're cut
        // at the edge then, not drawn over the left).
        float leftEnd = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
        float rightStart = ImGui::GetWindowWidth() - sectionsWidth(right) - ImGui::GetStyle().WindowPadding.x * 2.0f;
        ImGui::SameLine(std::max(rightStart, leftEnd + ImGui::GetStyle().ItemSpacing.x * 4.0f));
        drawSections(right, clicked);
        ImGui::EndMenuBar();
    }
    ImGui::End();
    return clicked;
}

auto statusBarText(const StatusBarData& data) -> std::string {
    auto text = std::format("{:.1f} fps   {:.2f} ms   GPU {}   {} / {} tris   camera {:.1f} m/s   CPU {}   GPU {}",
                            data.fps,
                            data.frameMs,
                            data.gpuMs > 0.0 ? std::format("{:.2f} ms", data.gpuMs) : std::string("-"),
                            countText(data.trianglesDrawn),
                            countText(data.trianglesScene),
                            data.cameraSpeed,
                            bytesText(data.cpuMemoryBytes),
                            bytesText(data.gpuMemoryBytes));
    if (!data.assetsConnected) {
        return text + "   no asset server";
    }
    return text + std::format("   assets {} requested  {} packed  {} cached  {} failed  {} in flight  {}",
                              data.assetsRequested,
                              data.assetsPacked,
                              data.assetsCached,
                              data.assetsFailed,
                              data.assetsInFlight,
                              bytesText(data.assetBytes));
}

auto StatusBarGatherer::gather(const RhiDevice& device, const AssetClient& assets, const CullResult& cull) -> StatusBarData {
    data.trianglesDrawn = cull.cameraTriangles;
    data.trianglesScene = cull.sceneTriangles;
    profile::frameHistory(frames);
    // Average over the last second of frames, newest first.
    double cpuSum = 0.0;
    double gpuSum = 0.0;
    size_t count = 0;
    size_t gpuCount = 0;
    for (auto it = frames.rbegin(); it != frames.rend() && cpuSum < 1000.0; ++it) {
        cpuSum += it->cpuMs;
        count++;
        if (it->gpuMs > 0.0) {
            gpuSum += it->gpuMs;
            gpuCount++;
        }
    }
    if (count > 0 && cpuSum > 0.0) {
        data.frameMs = cpuSum / (double) count;
        data.fps = 1000.0 / data.frameMs;
    }
    data.gpuMs = gpuCount > 0 ? gpuSum / (double) gpuCount : 0.0;

    auto now = profile::now();
    if (now - lastMemorySampleNs >= 250'000'000ull || lastMemorySampleNs == 0) {
        lastMemorySampleNs = now;
        data.cpuMemoryBytes = residentBytes();
        device.memoryHeaps(heaps);
        data.gpuMemoryBytes = 0;
        for (const auto& heap : heaps) {
            data.gpuMemoryBytes += heap.allocated;
        }
    }

    auto stats = assets.stats();
    data.assetsConnected = true;
    data.assetsRequested = stats.requested;
    data.assetsPacked = stats.packed;
    data.assetsCached = stats.cached;
    data.assetsFailed = stats.failed;
    data.assetsInFlight = stats.inFlight();
    data.assetBytes = stats.bytes;
    return data;
}
