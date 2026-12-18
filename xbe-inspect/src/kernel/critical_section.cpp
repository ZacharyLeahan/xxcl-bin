#include "rtl.hpp"
#include "../kernel.hpp"
#include "dispatcher.hpp"
#include "kpcr.hpp"

#include <atomic>

namespace xbe::kernel {
namespace {

// Xbox RTL_CRITICAL_SECTION has an embedded dispatcher header. The host
// waits on the owner word, so reusing the guest address needs no side table.
struct CriticalSection {
    Event synchronization;
    int32_t locks = -1;
    int32_t recursion = 0;
    void* owner = nullptr;
};
static_assert(sizeof(CriticalSection) == 28);

bool acquire(CriticalSection& cs, bool wait) {
    const auto self = current_thread_address();
    std::atomic_ref<void*> owner(cs.owner);
    std::atomic_ref<int32_t> locks(cs.locks);
    if (wait) ++locks;
    void* previous = nullptr;
    while (!owner.compare_exchange_strong(previous, self)) {
        if (previous == self) break;
        if (!wait) return false;
        owner.wait(previous);
        previous = nullptr;
    }
    if (!wait) ++locks;
    ++cs.recursion;
    return true;
}

} // namespace

extern "C" void __attribute__((stdcall)) xbox_RtlInitializeCriticalSection(void* object) {
    record_kernel_call(291);
    if (!object) return;
    auto& cs = *static_cast<CriticalSection*>(object);
    cs = {};
    xbox_KeInitializeEvent(&cs.synchronization, 1, 0);
}

extern "C" void __attribute__((stdcall)) xbox_RtlEnterCriticalSection(void* object) {
    record_kernel_call(277);
    if (object) acquire(*static_cast<CriticalSection*>(object), true);
}

extern "C" uint8_t __attribute__((stdcall)) xbox_RtlTryEnterCriticalSection(void* object) {
    record_kernel_call(306);
    return object && acquire(*static_cast<CriticalSection*>(object), false);
}

extern "C" void __attribute__((stdcall)) xbox_RtlLeaveCriticalSection(void* object) {
    record_kernel_call(294);
    if (!object) return;
    auto& cs = *static_cast<CriticalSection*>(object);
    std::atomic_ref<void*> owner(cs.owner);
    if (owner.load() != current_thread_address() || !cs.recursion) return;
    --std::atomic_ref<int32_t>(cs.locks);
    if (!--cs.recursion) {
        owner.store(nullptr);
        owner.notify_one();
    }
}

} // namespace xbe::kernel
