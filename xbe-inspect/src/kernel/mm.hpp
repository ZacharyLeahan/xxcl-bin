#pragma once
#include <cstddef>
#include <cstdint>
#include "guest_dma_memory.hpp"

typedef int32_t NTSTATUS;

namespace xbe {
namespace kernel {

void enable_direct_dma();

extern "C" void __attribute__((__stdcall__)) xbox_MmFreeContiguousMemory(void* BaseAddress);

extern "C" void* __attribute__((__stdcall__)) xbox_MmAllocateContiguousMemory(size_t NumberOfBytes);

extern "C" void* __attribute__((__stdcall__)) xbox_MmClaimGpuInstanceMemory(size_t NumberOfBytes, uint32_t* AllocationType);
extern "C" void* __attribute__((__stdcall__)) xbox_MmAllocateContiguousMemoryEx(
        size_t NumberOfBytes,
        uint32_t LowestAcceptableAddress,
        uint32_t HighestAcceptableAddress,
        uint32_t Alignment,
        uint32_t ProtectionType
    );

extern "C" NTSTATUS __attribute__((__stdcall__)) xbox_NtAllocateVirtualMemory(
    void** BaseAddress,
    uint32_t ZeroBits,
    size_t* RegionSize,
    uint32_t AllocationType,
    uint32_t Protect
);

extern "C" NTSTATUS __attribute__((__stdcall__)) xbox_NtFreeVirtualMemory(
    void** BaseAddress,
    size_t* RegionSize,
    uint32_t FreeType
);

extern "C" NTSTATUS __attribute__((__stdcall__)) xbox_MmPersistContiguousMemory(
    void* BaseAddress,
    uint32_t NumberOfBytes,
    uint8_t Persist
);

extern "C" void __attribute__((__stdcall__)) xbox_MmLockUnlockBufferPages(void* BaseAddress, uint32_t NumberOfBytes, uint8_t UnlockPages);

extern "C" uint32_t __attribute__((__stdcall__)) xbox_MmGetPhysicalAddress(void* BaseAddress);

extern "C" uint32_t __attribute__((__stdcall__)) xbox_MmQueryAllocationSize(void* BaseAddress);

} // namespace kernel
} // namespace xbe
