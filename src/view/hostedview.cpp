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
constexpr auto turnTimeout = std::chrono::milliseconds(100);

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
    editorPid = getppid();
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

auto HostedView::waitForTurn() -> void {
    PROFILE_ZONE("HostWaitForTurn", Wait);
    auto deadline = std::chrono::steady_clock::now() + turnTimeout;
    uint32_t seq = 0;
    bool waitForEditor = false;
    bool timedOut = false;
    {
        std::unique_lock lock(mutex);
        // The render thread has finished the frame submitted last: it published it, or it couldn't render it.
        if (!rendered.wait_until(lock, deadline, [this] { return renderedToken >= submittedToken; })) {
            timedOut = true;
        }
        waitForEditor = !timedOut && publishedToken == submittedToken && submittedToken > 0;
        seq = publishedSeq;
    }
    // The editor took it. A frame it never takes (its window is minimized) holds the view up to the deadline.
    if (waitForEditor && !writer->waitTaken(seq, deadline)) {
        timedOut = true;
    }
    if (timedOut) {
        std::lock_guard lock(mutex);
        counters.waitTimeouts++;
    }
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
    texts.clear();
    auto data = std::make_unique<FrameData>();
    {
        std::lock_guard lock(mutex);
        submittedToken++;
        data->token = submittedToken;
        data->info.inputSeq = counters.inputSeq;
    }
    data->info.frame = frame;
    data->info.camera = camera;
    data->info.cursor = cursor;
    data->info.wantsText = wantsText ? 1 : 0;
    snapshot.setExtension(framePublisher.index(), std::move(data));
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
    auto seq = owner.writer->publish(info);
    std::lock_guard lock(owner.mutex);
    owner.counters.published++;
    owner.publishedSeq = seq;
    owner.publishedToken = current->token;
}

auto HostedView::FramePublisher::endFrame(Renderer& /*renderer*/) -> void {
    if (!current) {
        return;
    }
    {
        std::lock_guard lock(owner.mutex);
        owner.renderedToken = std::max(owner.renderedToken, current->token);
    }
    owner.rendered.notify_all();
    current.reset();
}

auto HostedView::FramePublisher::destroy() -> void {
    if (readback != nullptr) {
        device->destroyBuffer(readback);
        readback = nullptr;
    }
}
