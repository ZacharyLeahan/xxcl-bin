#include "guest_dma_memory.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <span>
#include <sys/mman.h>
#include <unistd.h>

namespace xbe::kernel {
namespace {

constexpr uintptr_t aliases[] = {0, 0x80000000, 0xA0000000, 0xF0000000};
constexpr uintptr_t low_aliases[] = {0x80000000, 0xA0000000};
constexpr uint32_t page = 4096;
constexpr uint32_t end = guest_dma_memory_limit + 1;
constexpr uint32_t window_size = end - guest_dma_memory_start;
std::array<bool, window_size / page> available{};

bool map_views(int fd, uint32_t offset, uint32_t bytes, int protection,
               std::span<const uintptr_t> segments) {
    size_t mapped = 0;
    for (const auto segment : segments) {
        void* target = reinterpret_cast<void*>(segment + offset);
        void* view = mmap(target, bytes, protection, MAP_SHARED | MAP_FIXED_NOREPLACE, fd, offset);
        if (view != target) {
            if (view != MAP_FAILED) munmap(view, bytes);
            while (mapped) munmap(reinterpret_cast<void*>(segments[--mapped] + offset), bytes);
            return false;
        }
        ++mapped;
    }
    return true;
}

bool protect(uint32_t base, uint32_t bytes, int flags) {
    for (auto segment : aliases) {
        if (mprotect(reinterpret_cast<void*>(segment + base), bytes, flags)) return false;
    }
    return true;
}

auto page_at(uint32_t address) {
    return available.begin() + (address - guest_dma_memory_start) / page;
}

} // namespace

bool mm_init_physical_memory_mirrors() {
    // Reserve before SDL, pthread stacks or the native heap can fragment
    // the high write-combined view. Never replace a host library mapping.
    const int fd = memfd_create("xxcl-memory", MFD_CLOEXEC);
    if (fd < 0) return false;
    if (ftruncate(fd, end) ||
        !map_views(fd, 0, guest_dma_memory_start, PROT_READ | PROT_WRITE, low_aliases)) {
        close(fd);
        return false;
    }
    constexpr uint32_t chunk = 1u << 20;
    uint32_t usable = 0;
    for (uint32_t base = guest_dma_memory_start; base < end; base += chunk) {
        const auto bytes = std::min(chunk, end - base);
        if (!map_views(fd, base, bytes, PROT_NONE, aliases)) continue;
        std::fill_n(page_at(base), bytes / page, true);
        usable += bytes;
    }
    close(fd);
    std::printf("[MM] KSEG0/KSEG1 ready, %u KiB available for shared DMA views.\n", usable / 1024);
    return usable != 0;
}

// Allocation and release are serialized by the contiguous allocation table.
void* allocate_guest_dma_memory(uint32_t size, uint32_t alignment) {
    if (size % page || alignment < page) return nullptr;
    uint32_t candidate = guest_dma_memory_start;
    while (find_guest_dma_memory_address(size, alignment, candidate, candidate)) {
        const auto first = page_at(candidate), last = first + size / page;
        const auto in_use = std::find(first, last, false);
        if (in_use != last) {
            candidate += (in_use - first + 1) * page;
            continue;
        }
        if (!protect(candidate, size, PROT_READ | PROT_WRITE)) {
            protect(candidate, size, PROT_NONE);
            return nullptr;
        }
        std::fill(first, last, false);
        return std::memset(reinterpret_cast<void*>(candidate), 0, size);
    }
    return nullptr;
}

void release_guest_dma_memory(void* base, uint32_t size) {
    const auto address = reinterpret_cast<uintptr_t>(base);
    // A successful MADV_REMOVE also drops the shared physical backing.
    madvise(base, size, MADV_REMOVE);
    if (protect(address, size, PROT_NONE)) std::fill_n(page_at(address), size / page, true);
}

void* guest_dma_base(void* view) {
    const auto address = reinterpret_cast<uintptr_t>(view);
    for (auto segment : aliases) {
        const auto offset = address - segment;
        if (offset >= guest_dma_memory_start && offset <= guest_dma_memory_limit) {
            return reinterpret_cast<void*>(offset);
        }
    }
    return view;
}

} // namespace xbe::kernel
