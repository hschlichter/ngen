#include "sharedframes.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstring>
#include <ctime>
#include <format>
#include <linux/futex.h>
#include <new>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>

namespace sharedframes {

namespace {

constexpr uint32_t magicValue = 0x4e534652; // "NSFR"
constexpr uint32_t freshBit = 0x80;
constexpr uint32_t slotMask = 0x7f;
constexpr uint64_t pageBytes = 4096;

static_assert(std::atomic<uint32_t>::is_always_lock_free, "the header's atomics are shared between processes");

auto roundUp(uint64_t value, uint64_t to) -> uint64_t {
    return (value + to - 1) / to * to;
}

// The futex word of an atomic: shared (not FUTEX_PRIVATE), since the other side is another process.
auto futexWord(std::atomic<uint32_t>& value) -> uint32_t* {
    return reinterpret_cast<uint32_t*>(&value);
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
    auto width = std::min(header.wantedWidth.load(std::memory_order_relaxed), header.maxWidth);
    auto height = std::min(header.wantedHeight.load(std::memory_order_relaxed), header.maxHeight);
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

auto Writer::waitTaken(uint32_t frameSeq, std::chrono::steady_clock::time_point deadline) const -> bool {
    auto& word = memory.header().taken;
    while (true) {
        auto seen = word.load(std::memory_order_acquire);
        // Seqs only grow; the difference survives their wrapping.
        if ((int32_t) (seen - frameSeq) >= 0) {
            return true;
        }
        auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            return false;
        }
        auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now).count();
        timespec timeout = {.tv_sec = (time_t) (left / 1000000000), .tv_nsec = (long) (left % 1000000000)};
        syscall(SYS_futex, futexWord(word), FUTEX_WAIT, seen, &timeout, nullptr, 0);
    }
}

auto Reader::setWanted(uint32_t width, uint32_t height) -> void {
    auto& header = memory.header();
    header.wantedWidth.store(width, std::memory_order_relaxed);
    header.wantedHeight.store(height, std::memory_order_relaxed);
}

auto Reader::take() -> std::optional<Frame> {
    auto& header = memory.header();
    if ((header.middle.load(std::memory_order_acquire) & freshBit) == 0) {
        return std::nullopt;
    }
    auto old = header.middle.exchange(front, std::memory_order_acq_rel);
    front = old & slotMask;
    holding = true;
    header.taken.store(header.slots[front].seq, std::memory_order_release);
    syscall(SYS_futex, futexWord(header.taken), FUTEX_WAKE, INT_MAX, nullptr, nullptr, 0);
    return current();
}

auto Reader::current() const -> std::optional<Frame> {
    if (!holding) {
        return std::nullopt;
    }
    return Frame{.info = &memory.header().slots[front], .pixels = memory.pixels(front)};
}

} // namespace sharedframes
