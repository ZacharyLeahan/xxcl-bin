#include "../src/kernel/mm.hpp"
#include "../src/kernel/ex.hpp"
#include "../src/kernel/physical_memory.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <sys/mman.h>

using namespace xbe::kernel;

namespace {
void check(bool condition, const char* description) {
    if (!condition) {
        std::cerr << description << '\n';
        std::exit(1);
    }
}

void virtual_memory() {
    void* region = nullptr;
    size_t length = 0x2001;
    check(!xbox_NtAllocateVirtualMemory(&region, 0, &length, 0x3000, 4) && length == 0x3000,
          "commit rounds up to pages");
    auto bytes = static_cast<uint8_t*>(region);
    bytes[0] = 12;
    bytes[0x1000] = 34;
    bytes[0x2000] = 56;
    void* middle = bytes + 0x1011;
    size_t one = 1;
    check(!xbox_NtFreeVirtualMemory(&middle, &one, 0x4000) && one == 0x1000 &&
          middle == bytes + 0x1000, "unaligned partial decommit");
    check(!xbox_NtAllocateVirtualMemory(&middle, 0, &one, 0x1000, 4), "recommit a subrange");
    check(bytes[0] == 12 && bytes[0x1000] == 0 && bytes[0x2000] == 56, "decommit must be local");
    one = 0;
    check(xbox_NtFreeVirtualMemory(&middle, &one, 0x8000) < 0, "reject interior release");
    one = 0x3000;
    check(xbox_NtFreeVirtualMemory(&middle, &one, 0x4000) < 0, "reject out-of-range decommit");
    check(xbox_NtFreeVirtualMemory(&region, &length, 0x8000) < 0, "release size must be zero");
    length = 0;
    check(!xbox_NtFreeVirtualMemory(&region, &length, 0x8000) && length == 0x3000, "full release");
    length = 0;
    check(xbox_NtFreeVirtualMemory(&region, &length, 0x8000) < 0, "double release");
    int local = 0;
    void* unowned = &local;
    length = 1;
    check(xbox_NtFreeVirtualMemory(&unowned, &length, 0x4000) < 0, "reject host memory");
}

void dma() {
    // A host mapping in any one view must survive initialization untouched.
    void* target = reinterpret_cast<void*>(guest_dma_memory_start);
    void* occupied = mmap(target, 4096, PROT_READ | PROT_WRITE,
                          MAP_ANONYMOUS | MAP_PRIVATE | MAP_FIXED_NOREPLACE, -1, 0);
    check(occupied == target, "reserve first page for collision test");
    *static_cast<uint32_t*>(occupied) = 0xFEED1234;
    check(mm_init_physical_memory_mirrors(), "initialize guest aliases");
    auto cached = reinterpret_cast<volatile uint32_t*>(0x80000004u);
    auto uncached = reinterpret_cast<volatile uint32_t*>(0xA0000004u);
    *cached = 123;
    check(*uncached == 123, "low physical aliases");
    auto* base = static_cast<uint32_t*>(xbox_MmAllocateContiguousMemoryEx(4097, 0, 0, 0x4000, 4));
    auto address = reinterpret_cast<uintptr_t>(base);
    check(base && address != guest_dma_memory_start && !(address & 0x3FFF), "DMA first fit and alignment");
    check(*static_cast<uint32_t*>(occupied) == 0xFEED1234, "host mapping overwritten");
    auto* wc = reinterpret_cast<uint32_t*>(0xF0000000 + address);
    *static_cast<volatile uint32_t*>(wc) = 0xCAFEBABE;
    for (const auto segment : {0u, 0x80000000u, 0xA0000000u, 0xF0000000u}) {
        auto* alias = reinterpret_cast<uint32_t*>(segment + address);
        check(*static_cast<volatile uint32_t*>(alias) == 0xCAFEBABE, "incoherent DMA alias");
        check(xbox_MmGetPhysicalAddress(alias + 1) == xbox_MmGetPhysicalAddress(base) + 4,
              "alias physical address");
        check(xbox_MmQueryAllocationSize(alias) == 8192, "alias size");
    }
    {
        GuestDmaAccess lock;
        check(lock.words(address + 8188, 1).size() == 1, "final word is accessible");
        check(lock.words(address + 8188, 2).empty() && lock.words(address + 2, 1).empty(),
              "reject crossing or misaligned DMA");
    }
    xbox_MmFreeContiguousMemory(wc);
    check(GuestDmaAccess().words(address, 1).empty(), "GPU access after release");
    check(!xbox_MmQueryAllocationSize(base), "query after release");
    auto* second = static_cast<uint32_t*>(xbox_MmAllocateContiguousMemoryEx(4097, 0, 0, 0x4000, 4));
    check(second == base && !second[0], "reclaim and clear freed pages");
    xbox_MmFreeContiguousMemory(second);
    xbox_MmFreeContiguousMemory(second);
    check(!xbox_MmAllocateContiguousMemoryEx(UINT32_MAX, 0, 0, 4096, 4), "size overflow");
    munmap(occupied, 4096);
}
} // namespace

int main() {
    void* pool = xbox_ExAllocatePoolWithTag(120, 0);
    check(pool && xbox_ExQueryPoolBlockSize(pool) == 120, "pool size");
    xbox_ExFreePool(pool);
    check(!xbox_ExQueryPoolBlockSize(pool), "pool entry survives free");
    xbox_ExFreePool(pool);
    check(!xbox_ExAllocatePool(UINT32_MAX), "pool size overflow");
    virtual_memory();
    dma();
}
