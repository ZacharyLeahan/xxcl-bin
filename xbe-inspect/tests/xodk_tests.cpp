#include "../src/kernel/xodk.hpp"
#include "../src/kernel/exports.hpp"
#include "../src/kernel/handles.hpp"
#include "../src/kernel/mm.hpp"
#include "../src/kernel/ex.hpp"
#include "../src/kernel/hal.hpp"
#include "../src/kernel/nv2a.hpp"
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <unistd.h>

using namespace xbe::kernel;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); std::abort(); } } while (0)

int main() {
    CHECK(nv2a_init_mmio());
    CHECK(*reinterpret_cast<volatile uint32_t*>(0xfd680500) == 0xe01);
    CHECK((*reinterpret_cast<volatile uint32_t*>(0xfd100200) & 3) == 3);
    uint32_t reserved = 0;
    auto* instance = xbox_MmClaimGpuInstanceMemory(UINT32_MAX, &reserved);
    CHECK(instance && reserved == 0x10000 && xbox_MmGetPhysicalAddress(instance) == 0x03ff0000);
    CHECK(instance == xbox_MmClaimGpuInstanceMemory(UINT32_MAX, nullptr));
    *static_cast<uint32_t*>(instance) = 0x12345678;
    CHECK(*reinterpret_cast<volatile uint32_t*>(nv2a_ramin_base_address + reserved) == 0x12345678);
    uint32_t mode = 0;
    CHECK(!xbox_AvSendTVEncoderOption(nullptr, 6, 0, &mode) && mode == 0x101);
    uint32_t pll = 0;
    CHECK(xbox_HalReadWritePCISpace(0, 0x60, 0x6c, &pll, 4, 0) == 4 && pll == 0x801);
    for (auto id : {8,51,52,53,57,58,99,104,112,126,127,132,193,198,205,217,222,226,238,363})
        CHECK(get_kernel_export(id));
    for (auto id : {29,45,50,181,203,210,215,252,253,322,324,326,335,336,337,340,360})
        CHECK(get_kernel_export(id));
    uint8_t state[116]{}, hash[20]{};
    const uint8_t abc[] = "abc";
    xbox_XcSHAInit(state);
    xbox_XcSHAUpdate(state, abc, 1);
    xbox_XcSHAUpdate(state, abc + 1, 2);
    xbox_XcSHAFinal(state, hash);
    CHECK(!std::memcmp(hash, "\xa9\x99\x3e\x36\x47\x06\x81\x6a\xba\x3e\x25\x71\x78\x50\xc2\x6c\x9c\xd0\xd8\x9d", 20));
    uint8_t key[20];
    std::memset(key, 0x0b, 20);
    const uint8_t msg[] = "Hi There";
    xbox_XcHMAC(key, 20, msg, 3, msg + 3, 5, hash);
    CHECK(!std::memcmp(hash, "\xb6\x17\x31\x86\x55\x05\x72\x64\xe2\x8b\xc0\xb6\xfb\x37\x8c\x8e\xf1\x46\xbe\x00", 20));
    CHECK(xbox_PhyInitialize(0, nullptr) < 0 && !xbox_PhyGetLinkState(1));
    uint32_t saved = 123, readback = 0;
    CHECK(!xbox_ExSaveNonVolatileSetting(8, 4, &saved, 4));
    CHECK(!xbox_ExQueryNonVolatileSetting(8, nullptr, reinterpret_cast<uint8_t*>(&readback), 4, nullptr));
    CHECK(readback == saved);
    CHECK(!xbox_HalWriteSMBusValue(0x20, 8, 0, 0x55));
    CHECK(!xbox_HalReadSMBusValue(0x21, 8, 0, &readback) && readback == 0x55);
    CHECK(xbox_HalReadSMBusValue(0x77, 0, 0, &readback) < 0);
    int32_t i = 0;
    auto work = [&] { for (int j=0; j<1000; ++j) xbox_InterlockedIncrement(&i); };
    std::thread t(work);
    work();
    t.join();
    CHECK(xbox_InterlockedDecrement(&i) == 1999);
    CHECK(xbox_InterlockedCompareExchange(&i, 42, 1999) == 1999 && i == 42);
    List head{};
    Link a{}, b{};
    CHECK(!xbox_InterlockedPushEntrySList(&head, &a));
    CHECK(xbox_InterlockedPushEntrySList(&head, &b) == &a);
    CHECK(xbox_InterlockedPopEntrySList(&head) == &b && head.depth == 1);
    CHECK(xbox_InterlockedPopEntrySList(&head) == &a && !xbox_InterlockedPopEntrySList(&head));
    int64_t timeout = -10000;
    auto start = xbox_KeQueryPerformanceCounter();
    CHECK(xbox_KeDelayExecutionThread(0, 0, &timeout) == 0);
    CHECK(xbox_KeQueryPerformanceCounter() > start && xbox_KeQueryPerformanceFrequency());
    void* h = nullptr;
    int64_t zero = 0;
    CHECK(!xbox_NtCreateSemaphore(&h, nullptr, 1, 2));
    CHECK(!xbox_NtWaitForSingleObject(h, 0, &zero));
    CHECK(xbox_NtWaitForSingleObject(h, 0, &zero) == 0x102);
    CHECK(!xbox_NtReleaseSemaphore(h, 2, &i) && i == 0);
    CHECK(xbox_NtReleaseSemaphore(h, 1, nullptr) < 0);
    CHECK(!xbox_NtWaitForSingleObject(h, 0, &zero));
    CHECK(!xbox_NtWaitForSingleObject(h, 0, &zero));
    std::thread release([&]{ CHECK(!xbox_NtReleaseSemaphore(h, 1, nullptr)); });
    timeout = -10000000;
    CHECK(!xbox_NtWaitForSingleObject(h, 0, &timeout));
    release.join();
    CHECK(!close_kernel_handle(h));
    CHECK(!xbox_NtCreateEvent(&h, nullptr, 0, 1));
    CHECK(!xbox_NtPulseEvent(h, &i) && i == 1);
    CHECK(!close_kernel_handle(h));
    set_guest_image_name("/private/test.xbe");
    CHECK(std::string(xbox_XeImageFileName.Buffer) == "\\Device\\CdRom0\\test.xbe");
    set_guest_image_name("default.xbe", true);
    CHECK(std::string(xbox_XeImageFileName.Buffer) == "\\Device\\Harddisk0\\Partition1\\Apps\\KodiOmega\\default.xbe");
    char name[] = "\\??\\E:";
    STRING link{6, 7, name};
    OBJECT_ATTRIBUTES attrs{nullptr, &link, 0};
    CHECK(!xbox_NtOpenSymbolicLinkObject(&h, &attrs));
    char target[64]{};
    STRING result{0, 1, target};
    uint32_t needed = 0;
    CHECK(xbox_NtQuerySymbolicLinkObject(h, &result, &needed) < 0 && needed > 1);
    result.MaximumLength = sizeof(target);
    CHECK(!xbox_NtQuerySymbolicLinkObject(h, &result, &needed));
    CHECK(std::string(target) == "\\Device\\Harddisk0\\Partition1");
    CHECK(!close_kernel_handle(h));
    auto* file = std::tmpfile();
    CHECK(file);
    h = register_file_handle(dup(fileno(file)), false);
    int64_t size = 123;
    IO_STATUS_BLOCK ios{};
    CHECK(!xbox_NtSetInformationFile(h, &ios, &size, 8, 20));
    CHECK(lseek(fileno(file), 0, SEEK_END) == 123);
    size = 17;
    CHECK(!xbox_NtSetInformationFile(h, &ios, &size, 8, 14));
    CHECK(lseek(fileno(file), 0, SEEK_CUR) == 17);
    CHECK(!xbox_NtFlushBuffersFile(h, &ios));
    CHECK(!close_kernel_handle(h));
    std::fclose(file);
    void* base = nullptr;
    size_t length = 8192;
    CHECK(!xbox_NtAllocateVirtualMemory(&base, 0, &length, 0x2000, 4));
    MemoryInfo info{};
    CHECK(!xbox_NtQueryVirtualMemory(base, &info) && info.state == 0x2000 && info.size == length);
    length = 4096;
    CHECK(!xbox_NtAllocateVirtualMemory(&base, 0, &length, 0x1000, 4));
    CHECK(!xbox_NtQueryVirtualMemory(base, &info) && info.state == 0x1000 && info.size == length);
    CHECK(!xbox_NtFreeVirtualMemory(&base, &length, 0x4000));
    CHECK(!xbox_NtQueryVirtualMemory(base, &info) && info.state == 0x2000 && info.size == 8192);
    uint32_t stats[9]{36};
    CHECK(!xbox_MmQueryStatistics(stats) && stats[1] == 16384 && stats[3] == 0 && stats[4] == 8192);
    void* huge = nullptr;
    size_t huge_size = 65 * 1024 * 1024;
    CHECK(xbox_NtAllocateVirtualMemory(&huge, 0, &huge_size, 0x3000, 4) < 0);
    length = 0;
    CHECK(!xbox_NtFreeVirtualMemory(&base, &length, 0x8000));
    CHECK(!xbox_NtQueryVirtualMemory(base, &info) && info.state == 0x10000);
}
