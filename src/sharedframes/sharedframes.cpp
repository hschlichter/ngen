#include "sharedframes.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <format>
#include <new>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace sharedframes {

namespace {

constexpr uint32_t magicValue = 0x4e534652; // "NSFR"
constexpr uint32_t freshBit = 0x80;
constexpr uint32_t slotMask = 0x7f;
constexpr uint64_t pageBytes = 4096;

static_assert(std::atomic<uint32_t>::is_always_lock_free, "the header's atomics are shared between processes");
static_assert(std::atomic<uint64_t>::is_always_lock_free, "the header's atomics are shared between processes");

auto roundUp(uint64_t value, uint64_t to) -> uint64_t {
    return (value + to - 1) / to * to;
}

} // namespace

Memory::Memory(Memory&& other) noexcept
    : base(std::exchange(other.base, nullptr))
    , size(std::exchange(other.size, 0))
    , memfd(std::exchange(other.memfd, -1)) {
}

auto Memory::operator=(Memory&& other) noexcept -> Memory& {
    if (this != &other) {
        release();
        base = std::exchange(other.base, nullptr);
        size = std::exchange(other.size, 0);
        memfd = std::exchange(other.memfd, -1);
    }
    return *this;
}

Memory::~Memory() {
    release();
}

auto Memory::release() -> void {
    if (base != nullptr) {
        munmap(base, size);
        base = nullptr;
    }
    if (memfd >= 0) {
        close(memfd);
        memfd = -1;
    }
    size = 0;
}

auto Memory::create(uint32_t maxWidth, uint32_t maxHeight) -> std::expected<Memory, std::string> {
    if (maxWidth == 0 || maxHeight == 0) {
        return std::unexpected("frames of no size");
    }
    int fd = memfd_create("ngen-sharedframes", MFD_CLOEXEC);
    if (fd < 0) {
        return std::unexpected(std::format("memfd_create: {}", std::strerror(errno)));
    }
    auto pixelsOffset = roundUp(sizeof(Header), pageBytes);
    auto slotBytes = roundUp((uint64_t) maxWidth * maxHeight * 4, pageBytes);
    auto total = pixelsOffset + slotBytes * slotCount;
    if (ftruncate(fd, (off_t) total) != 0) {
        auto error = std::format("ftruncate to {} bytes: {}", total, std::strerror(errno));
        close(fd);
        return std::unexpected(error);
    }
    void* mapped = mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapped == MAP_FAILED) {
        auto error = std::format("mmap: {}", std::strerror(errno));
        close(fd);
        return std::unexpected(error);
    }
    auto* header = new (mapped) Header();
    header->magic = magicValue;
    header->headerVersion = version;
    header->maxWidth = maxWidth;
    header->maxHeight = maxHeight;
    header->slotBytes = slotBytes;
    header->pixelsOffset = pixelsOffset;
    header->readerPid = (int32_t) getpid();
    // The writer starts holding slot 0 and the reader slot 2 (Writer::back, Reader::front): slot 1 is in the middle, not fresh.
    header->middle.store(1, std::memory_order_release);
    Memory memory;
    memory.base = static_cast<std::byte*>(mapped);
    memory.size = total;
    memory.memfd = fd;
    return memory;
}

auto Memory::open(int fd) -> std::expected<Memory, std::string> {
    struct stat info = {};
    if (fstat(fd, &info) != 0) {
        auto error = std::format("fstat of fd {}: {}", fd, std::strerror(errno));
        close(fd);
        return std::unexpected(error);
    }
    auto total = (size_t) info.st_size;
    if (total < sizeof(Header)) {
        close(fd);
        return std::unexpected(std::format("fd {} holds {} bytes, less than the frames' header", fd, total));
    }
    void* mapped = mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapped == MAP_FAILED) {
        auto error = std::format("mmap of fd {}: {}", fd, std::strerror(errno));
        close(fd);
        return std::unexpected(error);
    }
    Memory memory;
    memory.base = static_cast<std::byte*>(mapped);
    memory.size = total;
    memory.memfd = fd;
    const auto& header = memory.header();
    if (header.magic != magicValue || header.headerVersion != version) {
        return std::unexpected(std::format("fd {} isn't shared frames of version {}", fd, version));
    }
    if (header.pixelsOffset + header.slotBytes * slotCount > total) {
        return std::unexpected(std::format("fd {} is smaller than its frames' header says", fd));
    }
    return memory;
}

auto Memory::pixels(uint32_t slot) const -> std::byte* {
    const auto& h = header();
    return base + h.pixelsOffset + (size_t) slot * h.slotBytes;
}

auto Writer::wanted() const -> std::array<uint32_t, 2> {
    const auto& header = memory.header();
    auto size = header.wantedSize.load(std::memory_order_relaxed);
    auto width = std::min((uint32_t) (size & 0xffffffffu), header.maxWidth);
    auto height = std::min((uint32_t) (size >> 32), header.maxHeight);
    return {width, height};
}

auto Writer::pixels() const -> std::span<std::byte> {
    return {memory.pixels(back), (size_t) memory.header().slotBytes};
}

auto Writer::publish(FrameInfo info) -> uint32_t {
    auto& header = memory.header();
    seq++;
    info.seq = seq;
    header.slots[back] = info;
    // The slot's pixels and info are written before the swap makes the slot the reader's to take.
    auto old = header.middle.exchange(back | freshBit, std::memory_order_acq_rel);
    back = old & slotMask;
    header.published.store(seq, std::memory_order_release);
    return seq;
}

auto Writer::taken() const -> uint32_t {
    return memory.header().taken.load(std::memory_order_acquire);
}

auto Writer::displayRate() const -> float {
    return (float) memory.header().displayMilliHz.load(std::memory_order_relaxed) / 1000.0f;
}

auto Reader::setWanted(uint32_t width, uint32_t height) -> void {
    auto& header = memory.header();
    header.wantedSize.store((uint64_t) width | ((uint64_t) height << 32), std::memory_order_relaxed);
}

auto Reader::setDisplayRate(float hz) -> void {
    auto milliHz = hz > 0.0f && hz < 1000.0f ? (uint32_t) (hz * 1000.0f) : 0u;
    memory.header().displayMilliHz.store(milliHz, std::memory_order_relaxed);
}

auto Reader::take() -> std::optional<Frame> {
    auto& header = memory.header();
    if ((header.middle.load(std::memory_order_acquire) & freshBit) == 0) {
        return std::nullopt;
    }
    auto old = header.middle.exchange(front, std::memory_order_acq_rel);
    front = old & slotMask;
    const auto& info = header.slots[front];
    header.taken.store(info.seq, std::memory_order_release);
    // The writer is another process: its size is checked against the memory before the pixels are read.
    bool fits = info.width > 0 && info.height > 0 && info.width <= header.maxWidth && info.height <= header.maxHeight &&
                (uint64_t) info.width * info.height * 4 <= header.slotBytes;
    if (!fits) {
        refusedFrames++;
        holding = false;
        return std::nullopt;
    }
    holding = true;
    return current();
}

auto Reader::current() const -> std::optional<Frame> {
    if (!holding) {
        return std::nullopt;
    }
    return Frame{.info = &memory.header().slots[front], .pixels = memory.pixels(front)};
}

} // namespace sharedframes
