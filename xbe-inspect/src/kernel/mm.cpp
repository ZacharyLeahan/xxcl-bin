#include "mm.hpp"
#include "nv2a.hpp"
#include "../kernel.hpp"
#include "guest_dma_memory.hpp"
#include "physical_memory.hpp"
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace xbe::kernel {
namespace {

struct Allocation {
    size_t bytes;
    bool shared;
    bool direct = false;
};
bool direct_dma = false;
std::unordered_map<void*, Allocation> allocations;
std::mutex allocations_mutex;

auto find_allocation(void* address) {
    auto it = allocations.find(address);
    if (it != allocations.end()) return it;
    it = allocations.find(guest_dma_base(address));
    if (it != allocations.end() && it->second.shared) return it;
    return allocations.end();
}

} // namespace

void enable_direct_dma() { direct_dma = true; }

uint32_t contiguous_pages() {
    std::lock_guard lock(allocations_mutex);
    uint64_t bytes = 0;
    for (const auto& entry : allocations) bytes += entry.second.bytes;
    return (bytes + 4095) / 4096;
}

extern "C" void __attribute__((stdcall)) xbox_MmFreeContiguousMemory(void* address) {
    record_kernel_call(171);
    std::lock_guard lock(allocations_mutex);
    auto it = find_allocation(address);
    if (it == allocations.end()) return;
    auto [base, allocation] = *it;
    // Wait for in-flight DMA accesses before revoking any view.
    physical_memory_unregister(base);
    allocations.erase(it);
    if (allocation.direct) return; // Permanent KSEG0 mirror, reusable after unregister.
    if (allocation.shared) release_guest_dma_memory(base, allocation.bytes);
    else std::free(base);
}

extern "C" void* __attribute__((__stdcall__)) xbox_MmClaimGpuInstanceMemory(
    size_t NumberOfBytes,
    uint32_t* AllocationType
) {
    xbe::record_kernel_call(168);
    // Query the reserved GPU instance area. The driver accesses the same
    // bytes through PRAMIN + offset, so never allocate a second buffer.
    if (NumberOfBytes == UINT32_MAX) {
        constexpr uint32_t offset = 0x10000;
        auto* const region = reinterpret_cast<void*>(nv2a_ramin_base_address + offset);
        static const auto physical = physical_memory_register(
            region, 0x10000, 4096, 0x03ff0000, 0x03ffffff);
        if (!physical) return nullptr;
        if (AllocationType) *AllocationType = offset;
        return region;
    }
    if (!NumberOfBytes || NumberOfBytes > UINT32_MAX - 4095) return nullptr;

    void* ptr = nullptr;
    
    size_t alloc_size = (NumberOfBytes + 4095) & ~4095;
    int res = posix_memalign(&ptr, 4096, alloc_size);

    if (res != 0 || !ptr) {
        if (AllocationType) *AllocationType = 0;
    printf("[KERNEL] MmClaimGpuInstanceMemory -> posix_memalign basarisiz! (Boyut: %zu)\n", NumberOfBytes);
        return nullptr;
    }

    memset(ptr, 0, alloc_size);
    if (!physical_memory_register(ptr, alloc_size, 4096, 0, 0)) {
        free(ptr);
        if (AllocationType) *AllocationType = 0;
        return nullptr;
    }

    if (AllocationType) *AllocationType = 0;
    std::lock_guard lock(allocations_mutex);
    allocations.emplace(ptr, Allocation{alloc_size, false});
    printf("[KERNEL] MmClaimGpuInstanceMemory -> Boyut: %zu bayt, AllocType: %p => Donen Ptr: %p\n",
           NumberOfBytes, AllocationType, ptr);

    return ptr;
}

extern "C" void* __attribute__((__stdcall__)) xbox_MmAllocateContiguousMemoryEx(
    size_t NumberOfBytes,
    uint32_t LowestAcceptableAddress,
    uint32_t HighestAcceptableAddress,
    uint32_t Alignment,
    uint32_t ProtectionType
) {
    xbe::record_kernel_call(166);
    if (!NumberOfBytes || NumberOfBytes > UINT32_MAX - 4095) return nullptr;

    size_t align = (Alignment > 4096) ? Alignment : 4096;
    if ((align & (align - 1)) != 0) {
        align = 4096;
    }

    size_t alloc_size = (NumberOfBytes + 4095) & ~4095;
    std::lock_guard lock(allocations_mutex);
    // XODK derives PFIFO jumps by masking KSEG0 pointers to 28 bits.
    // The pointer and MmGetPhysicalAddress must name the same GPU bytes.
    if (direct_dma) {
        void* ptr = register_direct_dma(alloc_size, align, LowestAcceptableAddress,
                                        HighestAcceptableAddress);
        if (!ptr) return nullptr;
        allocations.emplace(ptr, Allocation{alloc_size, false, true});
        return std::memset(ptr, 0, alloc_size);
    }
    void* ptr = allocate_guest_dma_memory(alloc_size, align);

    if (!ptr) {
        printf("[KERNEL] MmAllocateContiguousMemoryEx -> Xbox DMA adres araliginda tahsis basarisiz oldu.\n");
        return nullptr;
    }

    if (!physical_memory_register(ptr, alloc_size, align,
                                  LowestAcceptableAddress, HighestAcceptableAddress)) {
        release_guest_dma_memory(ptr, alloc_size);
        return nullptr;
    }

    allocations.emplace(ptr, Allocation{alloc_size, true});
    printf("[KERNEL] MmAllocateContiguousMemoryEx -> Boyut: %zu (0x%zX), Align: 0x%X, Protect: 0x%X => Ptr: %p\n",
           NumberOfBytes, NumberOfBytes, Alignment, ProtectionType, ptr);

    return ptr;
}

extern "C" void* __attribute__((__stdcall__)) xbox_MmAllocateContiguousMemory(size_t NumberOfBytes) {
    xbe::record_kernel_call(165);
    printf("[KERNEL] MmAllocateContiguousMemory cagrildi -> Boyut: %zu (0x%zX) bayt\n", NumberOfBytes, NumberOfBytes);

    if (NumberOfBytes == 0 || NumberOfBytes > 0x10000000) {
        return nullptr;
    }
    if (direct_dma) return xbox_MmAllocateContiguousMemoryEx(NumberOfBytes, 0, 0, 4096, 4);

    void* ptr = nullptr;
    
    size_t alloc_size = (NumberOfBytes + 4095) & ~4095;
    if (posix_memalign(&ptr, 4096, alloc_size) != 0) {

        printf("[KERNEL] MmAllocateContiguousMemory basarisiz! (posix_memalign hatasi)\n");
        return nullptr;
    }

    memset(ptr, 0, alloc_size);
    if (!physical_memory_register(ptr, alloc_size, 4096, 0, 0)) {
        free(ptr);
        return nullptr;
    }
    std::lock_guard lock(allocations_mutex);
    allocations.emplace(ptr, Allocation{alloc_size, false});
    return ptr;
}

extern "C" NTSTATUS __attribute__((__stdcall__)) xbox_MmPersistContiguousMemory(
    void* BaseAddress,
    uint32_t NumberOfBytes,
    uint8_t Persist
) {
    xbe::record_kernel_call(178);
    printf("[KERNEL] MmPersistContiguousMemory(BaseAddress: %p, Size: %u, Persist: %u) cagrildi.\n", BaseAddress, NumberOfBytes, Persist);
    
    // Nothing to do for persistence on our high-level Linux wrapper
    return 0; // STATUS_SUCCESS
}

extern "C" void __attribute__((__stdcall__)) xbox_MmLockUnlockBufferPages(
    void* BaseAddress,
    uint32_t NumberOfBytes,
    uint8_t UnlockPages
) {
    xbe::record_kernel_call(175);
    // Since our emulator uses virtual memory mapped directly, we don't strictly need to lock pages in physical RAM.
    // We can just ignore this or implement mlock/munlock if necessary.
    printf("[KERNEL] MmLockUnlockBufferPages(Addr: %p, Size: %u, Unlock: %u) cagrildi.\n", BaseAddress, NumberOfBytes, UnlockPages);
}

extern "C" uint32_t __attribute__((__stdcall__)) xbox_MmGetPhysicalAddress(void* BaseAddress) {
    xbe::record_kernel_call(173);
    const uintptr_t virt = reinterpret_cast<uintptr_t>(BaseAddress);
    uint32_t phys = physical_memory_from_host(BaseAddress);
    if (!phys && guest_dma_base(BaseAddress) != BaseAddress) {
        phys = physical_memory_from_host(guest_dma_base(BaseAddress));
    }
    if (phys == 0) {
        constexpr uintptr_t kseg0_end = 0x84000000;
        constexpr uintptr_t kseg1_end = 0xA4000000;
        if ((virt >= 0x80000000 && virt < kseg0_end) ||
            (virt >= 0xA0000000 && virt < kseg1_end)) {
            phys = static_cast<uint32_t>(virt & 0x1fffffff);
        } else {
            phys = xbe::kernel::physical_memory_map_page(BaseAddress);
        }
    }
    printf("[KERNEL] MmGetPhysicalAddress(Addr: %p) -> Phys: 0x%08X\n", BaseAddress, phys);
    return phys;
}

extern "C" uint32_t __attribute__((stdcall)) xbox_MmQueryAllocationSize(void* address) {
    record_kernel_call(180);
    std::lock_guard lock(allocations_mutex);
    const auto it = find_allocation(address);
    return it == allocations.end() ? 0 : it->second.bytes;
}

} // namespace xbe::kernel
