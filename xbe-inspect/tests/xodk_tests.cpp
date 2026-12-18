#include "../src/kernel/xodk.hpp"
#include "../src/kernel/exports.hpp"
#include "../src/kernel/handles.hpp"
#include "../src/kernel/mm.hpp"
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <unistd.h>

using namespace xbe::kernel;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); std::abort(); } } while (0)

int main() {
    for (auto id : {8,51,52,53,57,58,99,104,112,126,127,132,193,198,205,217,222,226,238,363})
        CHECK(get_kernel_export(id));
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
    length = 0;
    CHECK(!xbox_NtFreeVirtualMemory(&base, &length, 0x8000));
    CHECK(!xbox_NtQueryVirtualMemory(base, &info) && info.state == 0x10000);
}
