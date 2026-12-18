#pragma once

#include "dispatcher.hpp"
#include <pthread.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace xbe::kernel {

struct DirectoryCursor;
struct FileHandleRecord {
    int fd;
    bool cdrom;
    std::shared_ptr<DirectoryCursor> cursor{};
    std::string delete_path{};
    bool remove_on_close = false;
};

bool set_file_disposition(void*, bool);
void* register_file_handle(int fd, bool cdrom, std::shared_ptr<DirectoryCursor> cursor = {}, std::string delete_path = {});
struct ThreadObject {
    alignas(16) std::array<uint8_t, 0x2000> guest{};
    std::atomic<int32_t> base_increment{0};
    std::atomic<uint32_t> suspend_count{0};
    std::atomic<bool> ready{false};
    std::atomic<bool> finished{false};
    Event completion;
    std::atomic<bool> disable_boost{false};
};

void enter_guest_thread(std::shared_ptr<ThreadObject> thread);
void leave_guest_thread();
void install_thread_suspend_handler(uintptr_t image_start, size_t image_size);
void* register_thread_handle(pthread_t thread,
                             std::shared_ptr<ThreadObject> object = std::make_shared<ThreadObject>());

extern uint32_t xbox_PsThreadObjectType[8];
extern "C" {
    int32_t __attribute__((stdcall)) xbox_NtClearEvent(void*);
    int32_t __attribute__((stdcall)) xbox_NtCreateEvent(void**, void*, uint32_t, uint8_t);
    int32_t __attribute__((stdcall)) xbox_NtSetEvent(void*, int32_t*);
    int32_t __attribute__((stdcall)) xbox_NtWaitForSingleObject(void*, uint8_t, const int64_t*);
    int32_t __attribute__((stdcall)) xbox_NtWaitForSingleObjectEx(void*, uint32_t, uint8_t, const int64_t*);
    int32_t __attribute__((stdcall)) xbox_NtSuspendThread(void*, uint32_t*);
    int32_t __attribute__((stdcall)) xbox_NtResumeThread(void*, uint32_t*);
    int32_t __attribute__((stdcall)) xbox_ObReferenceObjectByHandle(void*, void*, void**);
    void __attribute__((fastcall)) xbox_ObfDereferenceObject(void*);
    int32_t __attribute__((stdcall)) xbox_KeSetBasePriorityThread(void*, int32_t);
    int32_t __attribute__((stdcall)) xbox_KeQueryBasePriorityThread(void*);
    uint32_t __attribute__((stdcall)) xbox_KeSetDisableBoostThread(void*, uint32_t);
}
bool lookup_file_handle(void* handle, FileHandleRecord& record);
int close_kernel_handle(void* handle);

} // namespace xbe::kernel
