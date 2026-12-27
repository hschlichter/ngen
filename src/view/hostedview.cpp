#include "hostedview.h"

#include "log.h"
#include "profile.h"
#include "renderer.h"
#include "rendersnapshot.h"
#include "rhicommandbuffer.h"
#include "rhidevice.h"
#include "rhiswapchain.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>
#include <unistd.h>

namespace {

constexpr uint32_t defaultWidth = 1280;
constexpr uint32_t defaultHeight = 720;

} // namespace

HostedView::HostedView() : framePublisher(*this) {
}

HostedView::~HostedView() = default;

auto HostedView::open(int fd) -> std::expected<void, std::string> {
    auto opened = sharedframes::Memory::open(fd);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    memory = std::move(*opened);
    writer.emplace(memory);
    // The editor that made the frames, as it wrote itself in: read from the header rather than getppid() now, which is the reaper's pid
    // already when the editor ended before this view got here.
    editorPid = memory.header().readerPid != 0 ? (pid_t) memory.header().readerPid : getppid();
    std::lock_guard lock(mutex);
    counters.maxWidth = memory.header().maxWidth;
    counters.maxHeight = memory.header().maxHeight;
    counters.editorPid = editorPid;
    LOG_EVENT("Engine", "HostFramesOpened", "hostedview")
        .text(std::format("hosted by the editor, pid {}: frames up to {}x{} in {} MB shared", editorPid, counters.maxWidth, counters.maxHeight, memory.bytes() >> 20))
        .field("editor_pid", (int64_t) editorPid)
        .field("max_width", (int64_t) counters.maxWidth)
        .field("max_height", (int64_t) counters.maxHeight);
    return {};
}

auto HostedView::size() const -> RhiExtent2D {
    auto wanted = writer->wanted();
    if (wanted[0] == 0 || wanted[1] == 0) {
        return {.width = defaultWidth, .height = std::min(defaultHeight, memory.header().maxHeight)};
    }
    return {.width = wanted[0], .height = wanted[1]};
}

auto HostedView::followSize(RhiOffscreenSwapchain& swapchain) -> RhiExtent2D {
    auto wanted = size();
    if (wanted.width != following.width || wanted.height != following.height) {
        following = wanted;
        swapchain.resize(wanted);
        std::lock_guard lock(mutex);
        counters.width = wanted.width;
        counters.height = wanted.height;
    }
    return wanted;
}

auto HostedView::editorGone() -> bool {
    if (getppid() == editorPid) {
        return false;
    }
    std::lock_guard lock(mutex);
    counters.editorGone = true;
    return true;
}

auto HostedView::pushInput(std::span<SDL_Event> events, uint64_t seq) -> void {
    for (auto& event : events) {
        SDL_PushEvent(&event);
    }
    std::lock_guard lock(mutex);
    counters.inputEvents += events.size();
    counters.inputSeq = std::max(counters.inputSeq, seq);
}

auto HostedView::keepText(std::string text) -> const char* {
    texts.push_back(std::move(text));
    return texts.back().c_str();
}

auto HostedView::fillSnapshot(RenderSnapshot& snapshot, uint64_t frame, const std::array<float, 5>& camera, int cursor, bool wantsText) -> void {
    // The texts go once no text event is left in SDL's queue. A frame's poll can end before the events a call pushed: a call answered in the
    // idle wait pushes them behind the poll sentinel the wait left, and the poll stops there, so they are polled by the next frame.
    if (!SDL_HasEvent(SDL_EVENT_TEXT_INPUT)) {
        texts.clear();
    }
    auto data = std::make_unique<FrameData>();
    {
        std::lock_guard lock(mutex);
        data->info.inputSeq = counters.inputSeq;
    }
    data->info.frame = frame;
    data->info.camera = camera;
    data->info.cursor = cursor;
    data->info.wantsText = wantsText ? 1 : 0;
    snapshot.setExtension(framePublisher.index(), std::move(data));
}

auto HostedView::displayRate() const -> float {
    std::lock_guard lock(mutex);
    return writer ? writer->displayRate() : 0.0f;
}

auto HostedView::stats() const -> Stats {
    std::lock_guard lock(mutex);
    auto out = counters;
    out.taken = writer ? writer->taken() : 0;
    return out;
}

auto HostedView::FramePublisher::init(const RenderExtensionContext& context) -> bool {
    device = &context.device;
    return true;
}

auto HostedView::FramePublisher::beginFrame(Renderer& /*renderer*/, RenderSnapshot& snapshot, RenderFrame& /*frame*/) -> void {
    current.reset();
    recorded = false;
    if (auto* data = snapshot.extension<FrameData>(index())) {
        current = std::move(*data);
    }
}

auto HostedView::FramePublisher::afterExecute(Renderer& /*renderer*/, RhiCommandBuffer* cmd, const RenderFrame& frame) -> void {
    if (!current) {
        return;
    }
    const auto& header = owner.memory.header();
    if (frame.extent.width > header.maxWidth || frame.extent.height > header.maxHeight) {
        unpublished("larger than the frames the editor shares", frame.extent);
        return;
    }
    // One buffer is enough: the frame's fence is waited for before the next frame records (afterSubmit).
    if (readback == nullptr || readbackExtent.width != frame.extent.width || readbackExtent.height != frame.extent.height) {
        if (readback != nullptr) {
            device->destroyBuffer(readback);
        }
        readback = device->createBuffer({
            .size = (uint64_t) frame.extent.width * frame.extent.height * 4,
            .usage = RhiBufferUsage::TransferDst,
            .memory = RhiMemoryUsage::GpuToCpu,
            .debugName = "hostedview.readback",
        });
        readbackExtent = frame.extent;
    }
    if (readback == nullptr) {
        unpublished("no readback buffer could be made", frame.extent);
        return;
    }
    // The last pass left the backbuffer in PresentSrc; it goes back there for the present.
    std::array<RhiTextureBarrierDesc, 1> toCopy = {{{.texture = frame.backbuffer, .oldState = RhiTextureState::PresentSrc, .newState = RhiTextureState::TransferSrc}}};
    cmd->pipelineBarrier(toCopy);
    cmd->copyTextureToBuffer(frame.backbuffer, readback, {.width = frame.extent.width, .height = frame.extent.height});
    std::array<RhiTextureBarrierDesc, 1> toPresent = {{{.texture = frame.backbuffer, .oldState = RhiTextureState::TransferSrc, .newState = RhiTextureState::PresentSrc}}};
    cmd->pipelineBarrier(toPresent);
    recorded = true;
}

auto HostedView::FramePublisher::unpublished(const char* why, RhiExtent2D extent) -> void {
    // Counted in status's host; logged once, as it repeats each frame until the size changes.
    uint64_t count = 0;
    {
        std::lock_guard lock(owner.mutex);
        count = ++owner.counters.unpublished;
    }
    if (count == 1) {
        LOG_ERROR("Engine", "HostFrameUnpublished", "hostedview")
            .text(std::format("a {}x{} frame isn't published to the editor: {}; counted in status's host.unpublished", extent.width, extent.height, why))
            .field("width", (int64_t) extent.width)
            .field("height", (int64_t) extent.height);
    }
}

auto HostedView::FramePublisher::afterSubmit(Renderer& renderer, const RenderFrame& frame) -> void {
    if (!recorded || !current) {
        return;
    }
    // The frame goes to the editor as soon as the GPU is done with it, not when its frame context comes round again.
    {
        PROFILE_ZONE("HostWaitFrame", Wait);
        renderer.waitForFrame();
    }
    auto bytes = (size_t) frame.extent.width * frame.extent.height * 4;
    auto target = owner.writer->pixels();
    {
        PROFILE_ZONE("HostCopyFrame", Render);
        std::memcpy(target.data(), device->mapBuffer(readback), bytes);
        device->unmapBuffer(readback);
    }
    auto info = current->info;
    info.width = frame.extent.width;
    info.height = frame.extent.height;
    owner.writer->publish(info);
    std::lock_guard lock(owner.mutex);
    owner.counters.published++;
}

auto HostedView::FramePublisher::endFrame(Renderer& /*renderer*/) -> void {
    current.reset();
}

auto HostedView::FramePublisher::destroy() -> void {
    if (readback != nullptr) {
        device->destroyBuffer(readback);
        readback = nullptr;
    }
}
