#include "mm.hpp"
#include "../kernel.hpp"

#include <map>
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
std::map<uintptr_t, size_t> reservations;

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
    if (!*base || (type & reserve)) {
        int flags = MAP_PRIVATE | MAP_ANONYMOUS;
        if (*base) flags |= MAP_FIXED_NOREPLACE;
        void* region = mmap(reinterpret_cast<void*>(start), length, access, flags, -1, 0);
        if (region == MAP_FAILED) return *base ? conflict : no_memory;
        start = reinterpret_cast<uintptr_t>(region);
        reservations.emplace(start, length);
    } else {
        if (!reserved(start, length)) return conflict;
        if (mprotect(reinterpret_cast<void*>(start), length, access)) return no_memory;
    }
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
    *base = pages;
    *size = length;
    return 0;
}

} // namespace xbe::kernel
