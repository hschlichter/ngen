#pragma once

#include "renderextension.h"
#include "sharedframes.h"

#include <SDL3/SDL_events.h>

#include <array>
#include <cstdint>
#include <deque>
#include <expected>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <sys/types.h>

class RhiBuffer;
class RhiOffscreenSwapchain;

// A view the editor hosts (ngen-view --host=<fd>), in its own process: it renders as a window's view does, into an offscreen swapchain, and
// each finished frame is copied into the frames it shares with the editor (src/sharedframes), which shows the newest. Its input comes from
// the editor's pane over RPC (view.host.input) as SDL events, which the frame polls as a window's; the size it renders at is the pane's, from
// the shared frames' header. The view ends when the editor does: its parent process changes. The time it waits and copies is in the
// profiler's zones (HostWaitFrame, HostCopyFrame).
//
// The view keeps its own rate, paced as any view is (FramePacing): it never waits for the editor, which shows the newest frame and skips
// those it never took.
class HostedView {
public:
    struct Stats {
        uint32_t maxWidth = 0;
        uint32_t maxHeight = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint64_t published = 0;
        uint64_t unpublished = 0; // frames rendered and not published: too large for the shared frames, or no readback buffer
        uint32_t taken = 0;
        uint64_t inputEvents = 0;
        uint64_t inputSeq = 0;
        pid_t editorPid = 0;
        bool editorGone = false;
    };

    HostedView();
    HostedView(const HostedView&) = delete;
    auto operator=(const HostedView&) -> HostedView& = delete;
    ~HostedView();

    // Maps the shared frames behind the inherited fd; the editor is the process that started this one.
    auto open(int fd) -> std::expected<void, std::string>;
    // The size to render at: the editor's pane, or 1280 by 720 before it said.
    auto size() const -> RhiExtent2D;
    // Main thread, once a frame: a new size from the editor reaches the swapchain (its next acquire is out of date).
    auto followSize(RhiOffscreenSwapchain& swapchain) -> RhiExtent2D;
    // The editor that started the view is gone.
    auto editorGone() -> bool;
    // The refresh rate of the editor's display, as it writes it into the shared frames; 0 when it doesn't know one.
    auto displayRate() const -> float;

    // Main thread, view.host.input: the pane's events, in order, into SDL's queue; seq counts the pane's input messages.
    auto pushInput(std::span<SDL_Event> events, uint64_t seq) -> void;
    // Main thread: typed text for an event, kept until a frame has polled it (fillSnapshot frees the texts once no text event is queued), since
    // SDL's queue doesn't copy it.
    auto keepText(std::string text) -> const char*;

    // Main thread, with the snapshot, after the frame polled its input: what the editor is told with the frame.
    auto fillSnapshot(RenderSnapshot& snapshot, uint64_t frame, const std::array<float, 5>& camera, int cursor, bool wantsText) -> void;
    // The render extension that publishes the frames; added to the renderer last, after the UI.
    auto publisher() -> RenderExtension& { return framePublisher; }
    auto stats() const -> Stats;

private:
    // The frame's data, from fillSnapshot.
    struct FrameData final : RenderExtensionData {
        sharedframes::FrameInfo info;
    };

    // Reads the backbuffer back after the UI, waits for the frame's fence after the submit (Renderer::waitForFrame), and copies it into the
    // shared frames.
    class FramePublisher final : public RenderExtension {
    public:
        explicit FramePublisher(HostedView& owner) : owner(owner) {}
        auto init(const RenderExtensionContext& context) -> bool override;
        auto beginFrame(Renderer& renderer, RenderSnapshot& snapshot, RenderFrame& frame) -> void override;
        auto afterExecute(Renderer& renderer, RhiCommandBuffer* cmd, const RenderFrame& frame) -> void override;
        auto afterSubmit(Renderer& renderer, const RenderFrame& frame) -> void override;
        auto endFrame(Renderer& renderer) -> void override;
        auto destroy() -> void override;

    private:
        // A frame that isn't published: counted, and logged the first time.
        auto unpublished(const char* why, RhiExtent2D extent) -> void;

        HostedView& owner;
        RhiDevice* device = nullptr;
        RhiBuffer* readback = nullptr;
        RhiExtent2D readbackExtent = {};
        std::optional<FrameData> current;
        bool recorded = false;
    };

    sharedframes::Memory memory;
    std::optional<sharedframes::Writer> writer;
    std::deque<std::string> texts;
    FramePublisher framePublisher;
    pid_t editorPid = 0;
    RhiExtent2D following = {};

    // The counters, written by the main loop and the render thread.
    mutable std::mutex mutex;
    Stats counters;
};
