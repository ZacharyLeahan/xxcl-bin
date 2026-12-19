#include "xodk.hpp"
#include "mm.hpp"
#include "../kernel.hpp"

#include <map>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <sys/mman.h>

namespace xbe::kernel {
namespace {

constexpr uint32_t commit = 0x1000, reserve = 0x2000, decommit = 0x4000, release = 0x8000;
constexpr uint32_t page_mask = 4095;
constexpr NTSTATUS invalid = static_cast<NTSTATUS>(0xC000000D);
constexpr NTSTATUS conflict = static_cast<NTSTATUS>(0xC0000018);
constexpr NTSTATUS no_memory = static_cast<NTSTATUS>(0xC0000017);
std::mutex vm_mutex;
constexpr uint32_t total_pages = 64 * 1024 * 1024 / 4096;
uint32_t image_pages = 0;
std::map<uintptr_t, size_t> reservations;
std::map<uintptr_t, uint32_t> initial_protection;
std::map<uintptr_t, uint32_t> committed_pages;
void forget_pages(uintptr_t start, size_t size) {
    committed_pages.erase(committed_pages.lower_bound(start), committed_pages.lower_bound(start + size));
}

bool page_range(void* base, size_t bytes, uintptr_t& start, size_t& length) {
    const uintptr_t address = reinterpret_cast<uintptr_t>(base);
    start = address & ~page_mask;
    const uint64_t end = (uint64_t{address} + bytes + page_mask) & ~uint64_t{page_mask};
    if (!bytes || end > UINT32_MAX) return false;
    length = end - start;
    return true;
}

bool reserved(uintptr_t start, size_t length) {
    auto after = reservations.upper_bound(start);
    if (after == reservations.begin()) return false;
    const auto& [base, bytes] = *std::prev(after);
    return start - base < bytes && length <= bytes - (start - base);
}

} // namespace

extern "C" NTSTATUS __attribute__((stdcall)) xbox_NtAllocateVirtualMemory(
    void** base, uint32_t zero_bits, size_t* size, uint32_t type, uint32_t protection) {
    xbe::record_kernel_call(184);
    uintptr_t start;
    size_t length;
    if (!base || !size || zero_bits || !(type & (reserve | commit)) ||
        !page_range(*base, *size, start, length)) return invalid;
    const int access = !(type & commit) || (protection & 1) ? PROT_NONE :
        (protection & 2) ? PROT_READ : PROT_READ | PROT_WRITE;
    std::lock_guard lock(vm_mutex);
    if (type & commit) {
        size_t added = length / 4096;
        if (*base && !(type & reserve)) {
            if (!reserved(start, length)) return conflict;
            for (auto it = committed_pages.lower_bound(start);
                 it != committed_pages.end() && it->first < start + length; ++it) --added;
        }
        if (added && added + committed_pages.size() + image_pages +
            contiguous_pages() + pool_pages() > total_pages) return no_memory;
    }
    if (!*base || (type & reserve)) {
        int flags = MAP_PRIVATE | MAP_ANONYMOUS;
        if (*base) flags |= MAP_FIXED_NOREPLACE;
        void* region = mmap(reinterpret_cast<void*>(start), length, access, flags, -1, 0);
        if (region == MAP_FAILED) return *base ? conflict : no_memory;
        start = reinterpret_cast<uintptr_t>(region);
        reservations.emplace(start, length);
        initial_protection[start] = protection;
    } else {
        if (!reserved(start, length)) return conflict;
        if (mprotect(reinterpret_cast<void*>(start), length, access)) return no_memory;
    }
    if (type & commit)
        for (size_t offset = 0; offset < length; offset += 4096)
            committed_pages[start + offset] = protection;
    *base = reinterpret_cast<void*>(start);
    *size = length;
    return 0;
}

extern "C" NTSTATUS __attribute__((stdcall)) xbox_NtFreeVirtualMemory(
    void** base, size_t* size, uint32_t type) {
    xbe::record_kernel_call(199);
    if (!base || !*base || !size) return invalid;
    std::lock_guard lock(vm_mutex);
    const auto region = reservations.find(reinterpret_cast<uintptr_t>(*base));
    if (type == release) {
        if (*size || region == reservations.end()) return invalid;
        if (munmap(*base, region->second)) return invalid;
        *size = region->second;
        forget_pages(region->first, region->second);
        initial_protection.erase(region->first);
        reservations.erase(region);
        return 0;
    }
    if (type != decommit) return invalid;
    uintptr_t start;
    size_t length;
    const size_t bytes = !*size && region != reservations.end() ? region->second : *size;
    if (!page_range(*base, bytes, start, length) || !reserved(start, length)) return invalid;
    auto* pages = reinterpret_cast<void*>(start);
    if (madvise(pages, length, MADV_DONTNEED) || mprotect(pages, length, PROT_NONE)) return invalid;
    forget_pages(start, length);
    *base = pages;
    *size = length;
    return 0;
}


extern "C" int32_t STD xbox_NtQueryVirtualMemory(void* address, MemoryInfo* info) {
    record_kernel_call(217);
    if (!info) return invalid;
    std::lock_guard lock(vm_mutex);
    const auto start = reinterpret_cast<uintptr_t>(address) & ~page_mask;
    const auto next = reservations.upper_bound(start);
    if (!reserved(start, 1)) {
        const auto end = next == reservations.end() ? UINT32_MAX & ~page_mask : next->first;
        if (end <= start) return invalid;
        *info = {start, 0, 0, end - start, 0x10000, 0, 0};
        return 0;
    }
    const auto [base, bytes] = *std::prev(next);
    auto page = committed_pages.lower_bound(start);
    const bool active = page != committed_pages.end() && page->first == start;
    const auto protection = active ? page->second : 0;
    uintptr_t end = base + bytes;
    if (!active && page != committed_pages.end() && page->first < end) end = page->first;
    if (active) {
        end = start;
        while (page != committed_pages.end() && end < base + bytes &&
               page->first == end && page->second == protection) {
            end += 4096;
            ++page;
        }
    }
    *info = {start, base, initial_protection.at(base), end - start,
             active ? commit : reserve, protection, 0x20000};
    return 0;
}


void set_image_bytes(uint32_t bytes) {
    std::lock_guard lock(vm_mutex);
    image_pages = bytes / 4096 + (bytes % 4096 != 0);
}

void sample_memory(uint32_t* out) {
    std::lock_guard lock(vm_mutex);
    const auto pool = pool_pages();
    const auto used = image_pages + contiguous_pages() + pool + committed_pages.size();
    uint32_t bytes = 0;
    for (auto& entry : reservations) bytes += entry.second;
    out[1] = total_pages;
    out[2] = used < total_pages ? total_pages - used : 0;
    out[3] = committed_pages.size() * 4096;
    out[4] = bytes;
    out[5] = 0;
    out[6] = pool;
    out[7] = 0;
    out[8] = image_pages;
}

extern "C" int32_t STD xbox_MmQueryStatistics(uint32_t* out) {
    record_kernel_call(181);
    if (!out || out[0] != 36) return invalid;
    sample_memory(out);
    if (std::getenv("XXCL_TRACE_MEMORY"))
        std::fprintf(stderr, "[RAM] available_pages=%u vm_bytes=%u reserved=%u pool_pages=%u image_pages=%u\n",
                     out[2], out[3], out[4], out[6], out[8]);
    return 0;
}

} // namespace xbe::kernel
