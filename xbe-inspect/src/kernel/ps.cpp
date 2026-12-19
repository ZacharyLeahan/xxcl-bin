#include "ps.hpp"
#include "handles.hpp"
#include "kpcr.hpp"
#include "../kernel.hpp"

#include <algorithm>
#include <csetjmp>
#include <cstring>
#include <memory>
#include <pthread.h>
#include <vector>

namespace xbe::kernel {
namespace {

struct Startup {
    StartRoutine start;
    void* context;
    SystemRoutine system;
    std::shared_ptr<ThreadObject> thread;
    uint32_t stack_size, tls_size;
};

thread_local std::jmp_buf* exit_point = nullptr;

void run_guest(const Startup& args) {
    // Only guest execution crosses this boundary. Keep the host ownership
    // objects in the caller so normal return and PsTerminate share cleanup.
    std::jmp_buf boundary;
    exit_point = &boundary;
    if (setjmp(boundary) == 0) {
        if (args.system) args.system(args.start, args.context);
        else args.start(args.context);
    }
    exit_point = nullptr;
}

void* start_thread(void* raw) {
    std::unique_ptr<Startup> args(static_cast<Startup*>(raw));
    auto& thread = *args->thread;
    thread.ready.wait(false);
    // Guest TLS is addressed relative to StackBase. The native x86 call
    // stack remains the pthread stack, with its own guard and unwind chain.
    // XODK places a four-byte self pointer immediately before 16-byte
    // aligned TLS data. Keep StackBase - TlsData equal to the requested size.
    const auto bytes = std::max(args->stack_size, 4096u);
    std::vector<uint8_t> stack(bytes + args->tls_size + 15);
    auto* first = stack.data() + bytes;
    const auto padding = (0u - (reinterpret_cast<uintptr_t>(first) + sizeof(void*))) & 15u;
    auto* top = first + padding + args->tls_size;
    auto* tls = args->tls_size ? top - args->tls_size : nullptr;
    if (args->tls_size >= sizeof(void*)) {
        void* data = tls + sizeof(void*);
        std::memcpy(tls, &data, sizeof(data));
    }
    XBOX_KPCR kpcr{};
    initialize_thread_kpcr(kpcr, thread.guest.data(), top, stack.data(), tls);
    enter_guest_thread(args->thread);
    run_guest(*args);
    leave_guest_thread();
    return nullptr;
}

} // namespace

extern "C" int32_t __attribute__((stdcall)) xbox_PsCreateSystemThreadEx(
    void** handle, uint32_t, uint32_t stack_size, uint32_t tls_size,
    void** thread_id, StartRoutine start, void* context, uint8_t suspended,
    uint8_t, SystemRoutine system) {
    record_kernel_call(255);
    if (!handle || !start || stack_size > 0x4000000 || tls_size > 0x4000000)
        return static_cast<int32_t>(0xC000000D);
    *handle = nullptr;
    auto thread = std::make_shared<ThreadObject>();
    thread->suspend_count = suspended != 0;
    const uint32_t unique = assign_thread_id(thread->guest.data());
    auto* args = new Startup{start, context, system, thread, stack_size, tls_size};
    pthread_t id;
    if (pthread_create(&id, nullptr, start_thread, args)) {
        delete args;
        return static_cast<int32_t>(0xC0000017);
    }
    pthread_detach(id);
    *handle = register_thread_handle(id, thread);
    if (thread_id) *thread_id = reinterpret_cast<void*>(unique);
    thread->ready = true;
    thread->ready.notify_one();
    return 0;
}

extern "C" [[noreturn]] void __attribute__((stdcall)) xbox_PsTerminateSystemThread(int32_t) {
    record_kernel_call(258);
    if (exit_point) std::longjmp(*exit_point, 1);
    pthread_exit(nullptr);
}

} // namespace xbe::kernel
