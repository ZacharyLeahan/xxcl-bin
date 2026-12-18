#include "xodk.hpp"
#include "kpcr.hpp"
#include "nt_time.hpp"
#include "../kernel.hpp"
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include <unistd.h>
#include <string>
#include <algorithm>

namespace xbe::kernel {
using namespace std::chrono;
static std::mutex list_mutex;

extern "C" uint32_t xbox_DbgPrint(const char* format, ...) {
    record_kernel_call(8);
    if (!format) return 0;
    va_list args;
    va_start(args, format);
    const int size = std::vfprintf(stderr, format, args);
    va_end(args);
    return size < 0 ? 0 : size;
}

extern "C" int xbox_RtlVsnprintf(char* dest, size_t capacity, const char* fmt, va_list args) {
    record_kernel_call(363);
    if (!fmt || (!dest && capacity)) return -1;
    int result = std::vsnprintf(dest, capacity, fmt, args);
    return result < 0 || static_cast<size_t>(result) >= capacity ? -1 : result;
}

extern "C" int32_t FAST xbox_InterlockedCompareExchange(int32_t* p, int32_t value, int32_t expected) {
    record_kernel_call(51);
    __atomic_compare_exchange_n(p, &expected, value, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}

extern "C" int32_t FAST xbox_InterlockedDecrement(int32_t* p) {
    record_kernel_call(52);
    return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST);
}

extern "C" int32_t FAST xbox_InterlockedIncrement(int32_t* p) {
    record_kernel_call(53);
    return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST);
}

extern "C" Link* FAST xbox_InterlockedPopEntrySList(List* head) {
    record_kernel_call(57);
    std::lock_guard lock(list_mutex);
    auto previous = head->next;
    if (previous) {
        head->next = previous->next;
        --head->depth;
    }
    return previous;
}

extern "C" Link* FAST xbox_InterlockedPushEntrySList(List* head, Link* entry) {
    record_kernel_call(58);
    std::lock_guard lock(list_mutex);
    entry->next = head->next;
    head->next = entry;
    ++head->depth;
    ++head->sequence;
    return entry->next;
}

extern "C" int32_t STD xbox_NtYieldExecution() {
    record_kernel_call(238);
    std::this_thread::yield();
    return 0;
}

extern "C" void* STD xbox_KeGetCurrentThread() {
    record_kernel_call(104);
    return current_thread_address();
}

extern "C" int32_t STD xbox_KeDelayExecutionThread(uint32_t, uint8_t, const int64_t* interval) {
    record_kernel_call(99);
    if (!interval) return static_cast<int32_t>(0xc000000d);
    const int64_t us = *interval / 10;
    if (*interval < 0) std::this_thread::sleep_for(microseconds(-us));
    else if (*interval) std::this_thread::sleep_until(sys_time<microseconds>(
        microseconds(us - unix_epoch_ticks / 10)));
    else std::this_thread::yield();
    return 0;
}

extern "C" uint64_t STD xbox_KeQueryPerformanceCounter() {
    record_kernel_call(126);
    return duration_cast<duration<uint64_t, std::ratio<1, 3375000>>>(
        steady_clock::now().time_since_epoch()).count();
}

extern "C" uint64_t STD xbox_KeQueryPerformanceFrequency() {
    record_kernel_call(127);
    return 3375000;
}

static std::string image_name;
STRING xbox_XeImageFileName{};
uint16_t xbox_XboxKrnlVersion[4]{1, 0, 5838, 1};
uint8_t xbox_XboxHardwareInfo[8]{0, 0, 0, 0, 0xa1, 0xd3, 0, 0};

void set_guest_image_name(const std::string& file, bool hdd) {
    if (hdd) image_name = "\\Device\\Harddisk0\\Partition1\\Apps\\KodiOmega\\default.xbe";
    else image_name = "\\Device\\CdRom0\\" + file.substr(file.find_last_of("/\\") + 1, 255);
    xbox_XeImageFileName = {static_cast<uint16_t>(image_name.size()),
                            static_cast<uint16_t>(image_name.size()+1), image_name.data()};
}

} // namespace xbe::kernel
