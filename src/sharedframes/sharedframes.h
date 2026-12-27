#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>

// Frames in memory that two processes share (src/sharedframes/README.md): one writes them (the view an editor hosts), the other shows the
// newest (the editor's 3D View pane). The memory is a memfd: a header, then three slots of pixels. The slots go round as a triple buffer: the
// writer fills the one it holds and swaps it for the middle one, the reader swaps the middle one for its own when the middle one is newer.
// Neither waits for the other: the writer publishes at its own rate, and the reader takes the newest, skipping those it never took.
namespace sharedframes {

inline constexpr uint32_t slotCount = 3;
inline constexpr uint32_t version = 4;

// What a frame says besides its pixels. The pixels are BGRA, 8 bits a channel, sRGB-encoded, rows of width * 4 bytes, top row first.
struct FrameInfo {
    uint32_t seq = 0;   // frames published so far, this one included
    uint64_t frame = 0; // the writer's own frame number
    uint32_t width = 0;
    uint32_t height = 0;
    std::array<float, 5> camera = {}; // x, y, z, yaw, pitch, as ngen-view's `camera` command takes them
    uint64_t inputSeq = 0;            // the last input the frame took (the writer's count)
    int32_t cursor = 0;               // the mouse cursor the writer's ImGui asks for (ImGuiMouseCursor)
    uint32_t wantsText = 0;           // the writer's ImGui wants typed text
};

// At the start of the memory. The fields after `slots` are atomics either side changes; the rest is fixed at creation.
struct Header {
    uint32_t magic = 0;
    uint32_t headerVersion = 0;
    uint32_t maxWidth = 0;
    uint32_t maxHeight = 0;
    uint64_t slotBytes = 0;
    uint64_t pixelsOffset = 0;
    int32_t readerPid = 0; // the process that made the memory (the editor): the writer is hosted by it while it runs
    std::array<FrameInfo, slotCount> slots = {};
    // The reader's: the size it shows the frames at, in pixels, the width in the low 32 bits and the height in the high, so the writer never
    // reads one side's new value with the other's old.
    std::atomic<uint64_t> wantedSize = 0;
    std::atomic<uint32_t> middle = 0;    // the slot between the two sides; freshBit when the writer put it there and the reader hasn't taken it
    std::atomic<uint32_t> published = 0; // the writer's: the last seq published
    std::atomic<uint32_t> taken = 0;     // the reader's: the seq of the frame it took last
    // The reader's: the refresh rate of the display it shows the frames on, in millihertz; 0 when it doesn't know one.
    std::atomic<uint32_t> displayMilliHz = 0;
};

// The mapping of the memory, owned: made by the reader (create), or by the writer from an fd it inherited (open).
class Memory {
public:
    Memory() = default;
    Memory(const Memory&) = delete;
    auto operator=(const Memory&) -> Memory& = delete;
    Memory(Memory&& other) noexcept;
    auto operator=(Memory&& other) noexcept -> Memory&;
    ~Memory();

    // A new memfd for frames up to maxWidth by maxHeight; its pages are only allocated as frames are written. Its fd closes on exec: a child
    // gets it by a dup2 at its start (ChildProcess::Options::passFd), and no other child does.
    static auto create(uint32_t maxWidth, uint32_t maxHeight) -> std::expected<Memory, std::string>;
    // The memory behind an fd, checked to be frames of this version; takes the fd.
    static auto open(int fd) -> std::expected<Memory, std::string>;

    [[nodiscard]] auto valid() const -> bool { return base != nullptr; }
    [[nodiscard]] auto fd() const -> int { return memfd; }
    [[nodiscard]] auto bytes() const -> size_t { return size; }
    auto header() const -> Header& { return *reinterpret_cast<Header*>(base); }
    auto pixels(uint32_t slot) const -> std::byte*;

private:
    auto release() -> void;

    std::byte* base = nullptr;
    size_t size = 0;
    int memfd = -1;
};

// The writing side. Holds the slot it fills.
class Writer {
public:
    explicit Writer(Memory& memory) : memory(memory) {}

    // The size the reader asks for, within the slots' size; 0 by 0 before it asked.
    auto wanted() const -> std::array<uint32_t, 2>;
    // The slot to fill: maxWidth * maxHeight * 4 bytes.
    auto pixels() const -> std::span<std::byte>;
    // Publishes the slot filled, with what it says; returns its seq. The writer holds another slot from here.
    auto publish(FrameInfo info) -> uint32_t;
    auto taken() const -> uint32_t;
    // The refresh rate of the reader's display, in hertz; 0 when it doesn't know one.
    auto displayRate() const -> float;

private:
    Memory& memory;
    uint32_t back = 0;
    uint32_t seq = 0;
};

// The reading side. Holds the slot shown.
class Reader {
public:
    struct Frame {
        const FrameInfo* info = nullptr;
        const std::byte* pixels = nullptr;
    };

    explicit Reader(Memory& memory) : memory(memory) {}

    auto setWanted(uint32_t width, uint32_t height) -> void;
    // The refresh rate of the display the frames are shown on, in hertz; 0 for none known.
    auto setDisplayRate(float hz) -> void;
    // The newest frame, when one came since the last take; its seq goes in `taken`. A frame whose size doesn't fit the slot (none, larger
    // than the largest size, more pixels than the slot holds) is taken and refused: none is given, and refused() counts it.
    auto take() -> std::optional<Frame>;
    // The frame taken last, while nothing newer is taken.
    auto current() const -> std::optional<Frame>;
    // Frames taken whose size didn't fit the slot.
    auto refused() const -> uint64_t {
        return refusedFrames;
    }

private:
    Memory& memory;
    uint32_t front = 2;
    bool holding = false;
    uint64_t refusedFrames = 0;
};

} // namespace sharedframes
