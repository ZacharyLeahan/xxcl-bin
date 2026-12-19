#pragma once
#include "dispatcher.hpp"
#include "types.hpp"
#include <cstdarg>
#include <string>
#include <cstddef>
#define STD __attribute__((stdcall))
#define FAST __attribute__((fastcall))

namespace xbe::kernel {
struct Link { Link* next; };
struct List { Link* next; uint16_t depth, sequence; };
struct Semaphore { Event header; int32_t limit; };
struct MemoryInfo {
    uintptr_t base, allocation;
    uint32_t initial, size, state, protection, type;
};
static_assert(sizeof(List) == 8 && sizeof(Semaphore) == 20 && sizeof(MemoryInfo) == 28);
extern "C" uint32_t xbox_DbgPrint(const char* format, ...);
extern "C" int xbox_RtlVsnprintf(char* dest, size_t capacity, const char* fmt, va_list args);
extern "C" int32_t FAST xbox_InterlockedCompareExchange(int32_t* p, int32_t value, int32_t expected);
extern "C" int32_t FAST xbox_InterlockedDecrement(int32_t* p);
extern "C" int32_t FAST xbox_InterlockedIncrement(int32_t* p);
extern "C" Link* FAST xbox_InterlockedPopEntrySList(List* head);
extern "C" Link* FAST xbox_InterlockedPushEntrySList(List* head, Link* entry);
extern "C" int32_t STD xbox_NtYieldExecution();
extern "C" void* STD xbox_KeGetCurrentThread();
extern "C" int32_t STD xbox_KeDelayExecutionThread(uint32_t, uint8_t, const int64_t* interval);
extern "C" uint64_t STD xbox_KeQueryPerformanceCounter();
extern "C" uint64_t STD xbox_KeQueryPerformanceFrequency();
extern "C" int32_t STD xbox_NtCreateSemaphore(void** output, void* attrs, int32_t initial, int32_t limit);
extern "C" int32_t STD xbox_NtReleaseSemaphore(void* h, int32_t count, int32_t* previous);
extern "C" int32_t STD xbox_NtPulseEvent(void* h, int32_t* previous);
extern "C" void STD xbox_KeInitializeSemaphore(Semaphore* sem, int32_t count, int32_t limit);
extern "C" int32_t STD xbox_KeReleaseSemaphore(Semaphore* sem, int32_t, int32_t count, uint8_t);
extern "C" int32_t STD xbox_NtFlushBuffersFile(void* h, IO_STATUS_BLOCK* ios);
extern "C" int32_t STD xbox_NtSetInformationFile(void* h, IO_STATUS_BLOCK* ios, void* info,
                                                uint32_t length, uint32_t kind);
extern "C" int32_t STD xbox_NtQueryVirtualMemory(void* address, MemoryInfo* info);

extern STRING xbox_XeImageFileName;
extern uint16_t xbox_XboxKrnlVersion[4];
extern uint8_t xbox_XboxHardwareInfo[8];
void set_guest_image_name(const std::string&, bool hdd = false);
extern "C" int32_t STD xbox_NtOpenSymbolicLinkObject(void**, OBJECT_ATTRIBUTES*);
extern "C" int32_t STD xbox_NtQuerySymbolicLinkObject(void*, STRING*, uint32_t*);
extern "C" int32_t STD xbox_NtQueryFullAttributesFile(OBJECT_ATTRIBUTES*, void*);

uint32_t pool_pages();
uint32_t contiguous_pages();
void set_image_bytes(uint32_t);
void sample_memory(uint32_t* out);
extern "C" void STD xbox_XcSHAInit(uint8_t* bytes);
extern "C" void STD xbox_XcSHAUpdate(uint8_t* bytes, const uint8_t* data, uint32_t length);
extern "C" void STD xbox_XcSHAFinal(uint8_t* bytes, uint8_t* digest);
extern "C" void STD xbox_XcHMAC(const uint8_t* key, uint32_t key_size, const uint8_t* first,
                              uint32_t n, const uint8_t* second, uint32_t m, uint8_t* digest);
extern "C" int32_t STD xbox_PhyInitialize(uint8_t, void*);
extern "C" uint32_t STD xbox_PhyGetLinkState(uint8_t);
extern "C" void STD xbox_HalInitiateShutdown();
extern "C" int32_t STD xbox_HalWriteSMBusValue(uint8_t slave, uint8_t reg, uint8_t word, uint32_t value);
extern "C" int32_t STD xbox_HalReadSMBusValue(uint8_t slave, uint8_t reg, uint8_t word, uint32_t* out);
extern "C" int32_t STD xbox_ExSaveNonVolatileSetting(uint32_t key, uint32_t type, const void* data, uint32_t bytes);
extern "C" int32_t STD xbox_MmQueryStatistics(uint32_t* out);

} // namespace xbe::kernel
