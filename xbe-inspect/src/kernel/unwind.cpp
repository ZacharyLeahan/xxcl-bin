#include "rtl.hpp"
#include "../kernel.hpp"

#include <cstdio>
#include <cstdlib>
#include <pthread.h>

namespace xbe::kernel {
namespace {

struct ExceptionRecord {
    uint32_t code, flags;
    void* previous;
    void* address;
    uint32_t count;
    uint32_t parameters[15];
};

// Integer and control fields of the x86 CONTEXT supplied to termination handlers.
struct alignas(16) Context {
    uint32_t flags;
    uint8_t debug_and_float[136];
    uint32_t gs, fs, es, ds, edi, esi, ebx, edx, ecx, eax;
    uint32_t ebp, eip, cs, eflags, esp, ss;
    uint8_t extended[512];
};
static_assert(offsetof(Context, eip) == 184);

struct Frame {
    Frame* next;
    int (__attribute__((cdecl)) *handler)(ExceptionRecord*, Frame*, Context*, Frame**);
};

[[noreturn]] void unwind_error(const char* reason) {
    std::fprintf(stderr, "[SEH] Cannot unwind guest frame: %s\n", reason);
    std::_Exit(1);
}

} // namespace

extern "C" void* __attribute__((stdcall)) xbox_RtlUnwind(
    void* target, void* ip, void* record, void* result) {
    record_kernel_call(312);
    auto* caller = __builtin_return_address(0);
    // x86 termination handlers resume at the caller. Jumping to a different
    // saved context and collided unwinds require full exception dispatch.
    if (ip && ip != caller) unwind_error("non-local continuation");
    auto* end = reinterpret_cast<Frame*>(UINTPTR_MAX);
    auto* stop = target ? static_cast<Frame*>(target) : end;
    Frame* frame;
    asm volatile("movl %%fs:0, %0" : "=r"(frame));
    if (frame == stop) return result;

    pthread_attr_t attr;
    if (pthread_getattr_np(pthread_self(), &attr)) unwind_error("missing stack");
    void* base = nullptr;
    size_t size = 0;
    const int error = pthread_attr_getstack(&attr, &base, &size);
    pthread_attr_destroy(&attr);
    if (error || size < sizeof(Frame)) unwind_error("bad stack bounds");

    ExceptionRecord generated{0xC0000027, 0, nullptr, caller, 0, {}};
    auto* exception = record ? static_cast<ExceptionRecord*>(record) : &generated;
    exception->flags |= target ? 2 : 6; // UNWINDING, optionally EXIT_UNWIND
    Context context{};
    context.flags = 0x10001;
    context.eip = reinterpret_cast<uintptr_t>(caller);
    context.eax = reinterpret_cast<uintptr_t>(result);
    context.ebp = *static_cast<uint32_t*>(__builtin_frame_address(0));
    context.esp = reinterpret_cast<uintptr_t>(__builtin_frame_address(0)) + 24;
    asm volatile("pushfl; popl %0" : "=r"(context.eflags));

    while (frame != stop) {
        const auto address = reinterpret_cast<uintptr_t>(frame);
        if ((address & 3) || address - reinterpret_cast<uintptr_t>(base) > size - sizeof(Frame) ||
            address >= reinterpret_cast<uintptr_t>(stop) || !frame->handler) unwind_error("invalid chain");
        auto* next = frame->next;
        if (reinterpret_cast<uintptr_t>(next) <= address) unwind_error("non-increasing frame");
        Frame* dispatcher = nullptr;
        const int disposition = frame->handler(exception, frame, &context, &dispatcher);
        if (disposition != 1) unwind_error("unsupported handler disposition");
        frame = next;
        asm volatile("movl %0, %%fs:0" : : "r"(frame) : "memory");
    }
    return result;
}

} // namespace xbe::kernel
