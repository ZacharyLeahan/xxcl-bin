#pragma once

#include <cstddef>
#include <mutex>
#include <span>
#include <cstdint>

namespace xbe::kernel {

void* register_direct_dma(size_t size, size_t alignment, uint32_t low, uint32_t high);

// Hold the registration lock while accessing a DMA allocation. A guest
// free must unregister it before unmapping the underlying pages.
class GuestDmaAccess {
public:
    GuestDmaAccess();
    std::span<uint32_t> words(uint32_t address, size_t count) const;
private:
    std::unique_lock<std::mutex> lock_;
};

uint32_t physical_memory_register(void* host_address, size_t size, size_t alignment,
                                  uint32_t lowest_address, uint32_t highest_address);
uint32_t physical_memory_map_page(void* host_address);
uint32_t physical_memory_from_host(const void* host_address);
void* physical_memory_to_host(uint32_t physical_address, size_t size = 1);
void* physical_memory_to_host_dma_alias(uint32_t dma_address, size_t size = 1);
bool physical_memory_unregister(void* host_address);

} // namespace xbe::kernel
