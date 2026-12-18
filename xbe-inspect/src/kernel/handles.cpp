#include "xodk.hpp"
#include "handles.hpp"
#include "vfs.hpp"
#include <cstring>

#include <cerrno>
#include <cstdint>
#include <map>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <csignal>
#include <ucontext.h>
#include <mutex>
#include <unistd.h>

namespace xbe::kernel {

namespace {

struct HandleRecord {
    std::shared_ptr<ThreadObject> thread;
    FileHandleRecord file;
    pthread_t pthread;
    std::shared_ptr<Event> event{};
    std::shared_ptr<std::string> link{};
};

struct ThreadReference {
    std::shared_ptr<ThreadObject> thread;
    unsigned count = 0;
};

std::map<void*, ThreadReference> references;
std::map<void*, HandleRecord> g_handles;
std::mutex g_handles_mutex;
uintptr_t g_next_handle = 0x10000;

void* allocate_handle(const HandleRecord& record) {
    std::lock_guard<std::mutex> lock(g_handles_mutex);
    void* handle = reinterpret_cast<void*>(g_next_handle++);
    g_handles.emplace(handle, record);
    return handle;
}

} // namespace

void* register_file_handle(int fd, bool cdrom, std::shared_ptr<DirectoryCursor> cursor, std::string delete_path) {
    return allocate_handle({nullptr, {fd, cdrom, std::move(cursor), std::move(delete_path)}, {}});
}

void* register_thread_handle(pthread_t thread, std::shared_ptr<ThreadObject> object) {
    return allocate_handle({std::move(object), {-1, false}, thread});
}

namespace {
thread_local std::shared_ptr<ThreadObject> current;
thread_local ThreadObject* signal_thread = nullptr;
uintptr_t guest_start = 0;
size_t guest_size = 0;

void park(ThreadObject& thread) {
    static_assert(std::atomic<uint32_t>::is_always_lock_free);
    while (const uint32_t count = thread.suspend_count.load()) {
        syscall(SYS_futex, &thread.suspend_count, FUTEX_WAIT_PRIVATE, count, nullptr, nullptr, 0);
    }
}

void on_suspend(int, siginfo_t*, void* raw) {
    const auto pc = static_cast<uintptr_t>(static_cast<ucontext_t*>(raw)->uc_mcontext.gregs[REG_EIP]);
    // Never park inside a host syscall or while holding a kernel lock.
    if (!signal_thread || pc - guest_start >= guest_size) return;
    const int saved = errno;
    park(*signal_thread);
    errno = saved;
}

std::shared_ptr<ThreadObject> find_thread_locked(void* handle, pthread_t& id) {
    if (reinterpret_cast<uintptr_t>(handle) == 0xFFFFFFFE) {
        id = pthread_self();
        return current;
    }
    const auto it = g_handles.find(handle);
    if (it == g_handles.end()) return {};
    id = it->second.pthread;
    return it->second.thread;
}
} // namespace

void install_thread_suspend_handler(uintptr_t image_start, size_t image_size) {
    guest_start = image_start;
    guest_size = image_size;
    struct sigaction action{};
    action.sa_sigaction = on_suspend;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&action.sa_mask);
    sigaction(SIGUSR2, &action, nullptr);
}

void enter_guest_thread(std::shared_ptr<ThreadObject> thread) {
    current = std::move(thread);
    signal_thread = current.get();
    park(*current);
}

void leave_guest_thread() {
    signal_thread = nullptr;
    current->finished = true;
    xbox_KeSetEvent(&current->completion, 0, false);
    current.reset();
}

extern "C" int32_t __attribute__((stdcall)) xbox_NtSuspendThread(void* handle, uint32_t* previous) {
    pthread_t id{};
    std::unique_lock lock(g_handles_mutex);
    auto thread = find_thread_locked(handle, id);
    if (!thread || thread->finished) return static_cast<int32_t>(0xC0000008);
    if (thread->suspend_count >= 127) return static_cast<int32_t>(0xC000004A);
    const uint32_t count = thread->suspend_count++;
    if (previous) *previous = count;
    lock.unlock();
    if (pthread_equal(id, pthread_self())) park(*thread);
    else if (count == 0 && guest_size) pthread_kill(id, SIGUSR2);
    return 0;
}

extern "C" int32_t __attribute__((stdcall)) xbox_NtResumeThread(void* handle, uint32_t* previous) {
    std::lock_guard lock(g_handles_mutex);
    pthread_t id{};
    auto thread = find_thread_locked(handle, id);
    if (!thread) return static_cast<int32_t>(0xC0000008);
    const uint32_t count = thread->suspend_count;
    if (previous) *previous = count;
    if (count && !--thread->suspend_count) {
        syscall(SYS_futex, &thread->suspend_count, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
    }
    return 0;
}

uint32_t xbox_PsThreadObjectType[8]{};

extern "C" int32_t __attribute__((stdcall)) xbox_ObReferenceObjectByHandle(
    void* handle, void* type, void** output) {
    if (!output) return static_cast<int32_t>(0xC000000D);
    *output = nullptr;
    std::lock_guard lock(g_handles_mutex);
    pthread_t id{};
    const auto thread = find_thread_locked(handle, id);
    if (!thread && !g_handles.count(handle)) return static_cast<int32_t>(0xC0000008);
    if (!thread || (type && type != xbox_PsThreadObjectType)) {
        return static_cast<int32_t>(0xC0000024);
    }
    *output = thread->guest.data();
    auto& ref = references[*output];
    ref.thread = thread;
    ++ref.count;
    return 0;
}

extern "C" void __attribute__((fastcall)) xbox_ObfDereferenceObject(void* object) {
    std::lock_guard lock(g_handles_mutex);
    const auto it = references.find(object);
    if (it != references.end() && !--it->second.count) references.erase(it);
}

static std::shared_ptr<ThreadObject> referenced_thread(void* object) {
    std::lock_guard lock(g_handles_mutex);
    const auto it = references.find(object);
    return it == references.end() ? nullptr : it->second.thread;
}

// Guest priority metadata is independent of the Linux scheduling policy.
extern "C" int32_t __attribute__((stdcall)) xbox_KeSetBasePriorityThread(void* object, int32_t value) {
    const auto thread = referenced_thread(object);
    return thread ? thread->base_increment.exchange(value) : 0;
}

extern "C" int32_t __attribute__((stdcall)) xbox_KeQueryBasePriorityThread(void* object) {
    const auto thread = referenced_thread(object);
    return thread ? thread->base_increment.load() : 0;
}

extern "C" uint32_t __attribute__((stdcall)) xbox_KeSetDisableBoostThread(void* object, uint32_t value) {
    const auto thread = referenced_thread(object);
    return thread && thread->disable_boost.exchange(value != 0);
}

extern "C" int32_t __attribute__((stdcall)) xbox_NtCreateEvent(
    void** output, void* attributes, uint32_t type, uint8_t initial) {
    if (!output || type > 1) return static_cast<int32_t>(0xC000000D);
    *output = nullptr;
    if (attributes) return static_cast<int32_t>(0xC00000BB);
    auto event = std::make_shared<Event>();
    event->type = type;
    event->state = initial != 0;
    *output = allocate_handle({nullptr, {-1, false}, {}, event});
    return 0;
}

extern "C" int32_t __attribute__((stdcall)) xbox_NtClearEvent(void* handle) {
    std::lock_guard lock(g_handles_mutex);
    const auto it = g_handles.find(handle);
    if (it == g_handles.end() || !it->second.event || it->second.event->type == 5) return static_cast<int32_t>(0xC0000008);
    clear_event(*it->second.event);
    return 0;
}

extern "C" int32_t __attribute__((stdcall)) xbox_NtSetEvent(void* handle, int32_t* previous) {
    std::lock_guard lock(g_handles_mutex);
    const auto it = g_handles.find(handle);
    if (it == g_handles.end() || !it->second.event || it->second.event->type == 5) return static_cast<int32_t>(0xC0000008);
    const int32_t state = xbox_KeSetEvent(it->second.event.get(), 0, false);
    if (previous) *previous = state;
    return 0;
}

extern "C" int32_t __attribute__((stdcall)) xbox_NtWaitForSingleObjectEx(
    void* handle, uint32_t mode, uint8_t alertable, const int64_t* timeout) {
    std::unique_lock lock(g_handles_mutex);
    const auto it = g_handles.find(handle);
    if (it == g_handles.end()) return static_cast<int32_t>(0xC0000008);
    const auto record = it->second;
    lock.unlock();
    auto* event = record.thread ? &record.thread->completion : record.event.get();
    if (!event) return static_cast<int32_t>(0xC0000024);
    return xbox_KeWaitForSingleObject(event, 0, mode, alertable, timeout);
}

extern "C" int32_t __attribute__((stdcall)) xbox_NtWaitForSingleObject(
    void* handle, uint8_t alertable, const int64_t* timeout) {
    return xbox_NtWaitForSingleObjectEx(handle, 0, alertable, timeout);
}

bool lookup_file_handle(void* handle, FileHandleRecord& record) {
    std::lock_guard<std::mutex> lock(g_handles_mutex);
    const auto it = g_handles.find(handle);
    if (it == g_handles.end() || it->second.file.fd < 0) return false;
    record = it->second.file;
    return true;
}

bool set_file_disposition(void* handle, bool remove) {
    std::lock_guard lock(g_handles_mutex);
    auto it = g_handles.find(handle);
    if (it == g_handles.end() || it->second.file.cdrom || it->second.file.delete_path.empty())
        return false;
    it->second.file.remove_on_close = remove;
    return true;
}

int close_kernel_handle(void* handle) {
    HandleRecord record{};
    {
        std::lock_guard<std::mutex> lock(g_handles_mutex);
        const auto it = g_handles.find(handle);
        if (it == g_handles.end()) return EBADF;
        record = it->second;
        g_handles.erase(it);
    }
    if (record.thread || record.event || record.link) return 0;
    const auto& file = record.file;
    const int error = file.remove_on_close ? vfs_remove_open_file(file.delete_path, file.fd) : 0;
    const int result = close(file.fd);
    return error ? error : result == 0 ? 0 : errno;
}


extern "C" int32_t STD xbox_NtCreateSemaphore(void** output, void* attrs, int32_t initial, int32_t limit) {
    if (!output || limit <= 0 || initial < 0 || initial > limit) return static_cast<int32_t>(0xc000000d);
    if (attrs) return static_cast<int32_t>(0xc00000bb);
    auto sem = std::make_shared<Semaphore>();
    xbox_KeInitializeSemaphore(sem.get(), initial, limit);
    *output = allocate_handle({nullptr, {-1, false}, {}, std::shared_ptr<Event>(sem, &sem->header)});
    return 0;
}

extern "C" int32_t STD xbox_NtReleaseSemaphore(void* h, int32_t count, int32_t* previous) {
    std::lock_guard lock(g_handles_mutex);
    auto it = g_handles.find(h);
    if (it == g_handles.end() || !it->second.event || it->second.event->type != 5)
        return static_cast<int32_t>(0xc0000008);
    if (count <= 0) return static_cast<int32_t>(0xc000000d);
    auto* sem = reinterpret_cast<Semaphore*>(it->second.event.get());
    auto old = xbox_KeReleaseSemaphore(sem, 0, count, 0);
    if (old < 0) return old;
    if (previous) *previous = old;
    return 0;
}

extern "C" int32_t STD xbox_NtPulseEvent(void* h, int32_t* previous) {
    std::lock_guard lock(g_handles_mutex);
    auto it = g_handles.find(h);
    if (it == g_handles.end() || !it->second.event || it->second.event->type > 1)
        return static_cast<int32_t>(0xc0000008);
    auto old = xbox_KePulseEvent(it->second.event.get(), 0, false);
    if (previous) *previous = old;
    return 0;
}


extern "C" int32_t STD xbox_NtOpenSymbolicLinkObject(void** out, OBJECT_ATTRIBUTES* attrs) {
    if (!out || !attrs || attrs->RootDirectory || !attrs->ObjectName || !attrs->ObjectName->Buffer)
        return static_cast<int32_t>(0xc000000d);
    *out = nullptr;
    auto name = attrs->ObjectName;
    auto target = std::make_shared<std::string>();
    if (!vfs_read_link(std::string(name->Buffer, name->Length), *target))
        return static_cast<int32_t>(0xc0000034);
    *out = allocate_handle({nullptr, {-1, false}, {}, {}, target});
    return 0;
}

extern "C" int32_t STD xbox_NtQuerySymbolicLinkObject(void* h, STRING* out, uint32_t* length) {
    std::lock_guard lock(g_handles_mutex);
    auto it = g_handles.find(h);
    if (it == g_handles.end() || !it->second.link) return static_cast<int32_t>(0xc0000008);
    const auto& value = *it->second.link;
    if (length) *length = value.size();
    if (!out || !out->Buffer || value.size() > out->MaximumLength) return static_cast<int32_t>(0xc0000023);
    std::memcpy(out->Buffer, value.data(), value.size());
    out->Length = value.size();
    if (out->MaximumLength > out->Length) out->Buffer[out->Length] = 0;
    return 0;
}

} // namespace xbe::kernel
