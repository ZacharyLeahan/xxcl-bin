#include "../kernel.hpp"
#include "ex.hpp"
#include "xodk.hpp"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <unordered_map>
#include <mutex>

static std::unordered_map<void*, size_t> pool_allocs;
static std::mutex pool_allocs_mutex;

static std::mutex settings_mutex;
static std::unordered_map<uint32_t, uint32_t> saved_settings;

namespace xbe::kernel {
uint32_t pool_pages() {
    std::lock_guard lock(pool_allocs_mutex);
    uint64_t bytes = 0;
    for (const auto& entry : pool_allocs) bytes += entry.second;
    return (bytes + 4095) / 4096;
}

// User DWORD settings are private to this guest process.
extern "C" int32_t STD xbox_ExSaveNonVolatileSetting(uint32_t key, uint32_t type, const void* data, uint32_t bytes) {
    record_kernel_call(29);
    if (key >= 0x100 || type != 4 || !data || bytes != 4) return static_cast<int32_t>(0xc000000d);
    std::lock_guard lock(settings_mutex);
    std::memcpy(&saved_settings[key], data, 4);
    return 0;
}
}

static void* allocate_pool(uint32_t bytes) {
    if (!bytes) return nullptr;
    void* ptr = std::calloc(1, bytes);
    if (!ptr) return nullptr;
    std::lock_guard lock(pool_allocs_mutex);
    pool_allocs.emplace(ptr, bytes);
    return ptr;
}

extern "C" {
    NTSTATUS __attribute__((__stdcall__)) xbox_ExQueryNonVolatileSetting(
        uint32_t ValueIndex,
        uint32_t* Type,
        uint8_t* Value,
        uint32_t ValueLength,
        uint32_t* ResultLength
    ) {
        printf("[KERNEL] ExQueryNonVolatileSetting(Index: %u, Length: %u) called.\n", ValueIndex, ValueLength);
        
        if (ResultLength) *ResultLength = 4;
        if (Type) *Type = 4; // REG_DWORD by default
        
        uint32_t dummy_val = 0;
        
        switch(ValueIndex) {
            case 7: // XC_LANGUAGE
                dummy_val = 1; // English
                break;
            case 8: // XC_VIDEO
                dummy_val = 0; // standard
                break;
            case 9: // XC_AUDIO
                dummy_val = 0; // Stereo
                break;
            case 10: // XC_P_CONTROL_GAMES
                dummy_val = 0; // All ages
                break;
            case 17: // XC_MISC (0x11)
                dummy_val = 0;
                break;
            case 259: // XC_FACTORY_AV_REGION (0x103)
                dummy_val = 2; // PAL, or 1 for NTSC
                break;
            case 260: // XC_FACTORY_GAME_REGION (0x104)
                dummy_val = 4; // Europe/Rest of World. 1=NA, 2=Japan, 4=RoW
                break;
            default:
                dummy_val = 0;
                break;
        }
        
        {
            std::lock_guard lock(settings_mutex);
            auto it = saved_settings.find(ValueIndex);
            if (it != saved_settings.end()) dummy_val = it->second;
        }
        if (Value && ValueLength >= 4) {
            *(uint32_t*)Value = dummy_val;
        } else if (Value && ValueLength > 0) {
            memset(Value, 0, ValueLength);
        }
        return 0;
    }


    void* __attribute__((__stdcall__)) xbox_ExAllocatePool(uint32_t NumberOfBytes) {
        xbe::record_kernel_call(14);
        return allocate_pool(NumberOfBytes);
    }

    void* __attribute__((stdcall)) xbox_ExAllocatePoolWithTag(uint32_t bytes, uint32_t) {
        xbe::record_kernel_call(15);
        return allocate_pool(bytes);
    }

    void __attribute__((stdcall)) xbox_ExFreePool(void* ptr) {
        xbe::record_kernel_call(17);
        std::lock_guard lock(pool_allocs_mutex);
        if (pool_allocs.erase(ptr)) std::free(ptr);
    }

    uint32_t __attribute__((stdcall)) xbox_ExQueryPoolBlockSize(void* ptr) {
        xbe::record_kernel_call(23);
        std::lock_guard lock(pool_allocs_mutex);
        const auto it = pool_allocs.find(ptr);
        return it != pool_allocs.end() ? it->second : 0;
    }
}
