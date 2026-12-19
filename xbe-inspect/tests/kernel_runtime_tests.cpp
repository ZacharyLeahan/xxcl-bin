#include "../src/kernel/dispatcher.hpp"
#include "../src/kernel/handles.hpp"
#include "../src/kernel/ke.hpp"
#include "../src/kernel/kpcr.hpp"
#include "../src/kernel/nt_time.hpp"
#include "../src/kernel/ps.hpp"
#include "../src/kernel/rtl.hpp"

#include <array>
#include <atomic>
#include <cfenv>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>

using namespace xbe::kernel;

namespace {

void check(bool condition, const char* description) {
    if (!condition) {
        std::cerr << description << '\n';
        std::exit(1);
    }
}

void time_fields() {
    TimeFields f{};
    int64_t timestamp = 0;
    xbox_RtlTimeToTimeFields(&timestamp, &f);
    check(f.year == 1601 && f.month == 1 && f.day == 1 && f.weekday == 1, "NT epoch");
    timestamp = unix_epoch_ticks - 1;
    xbox_RtlTimeToTimeFields(&timestamp, &f);
    check(f.year == 1969 && f.day == 31 && f.hour == 23 && f.milliseconds == 999,
          "time before Unix epoch");
    f = {2000, 2, 29, 23, 59, 58, 321, 0};
    check(xbox_RtlTimeFieldsToTime(&f, &timestamp), "valid leap day");
    xbox_RtlTimeToTimeFields(&timestamp, &f);
    check(f.year == 2000 && f.month == 2 && f.day == 29 && f.weekday == 2 &&
          f.milliseconds == 321 && f.second == 58 && f.minute == 59 && f.hour == 23, "round trip");
    f.year = 1900;
    const auto saved = timestamp;
    check(!xbox_RtlTimeFieldsToTime(&f, &timestamp) && timestamp == saved, "invalid leap day");
    f = {32767, 1, 1, 0, 0, 0, 0, 0};
    check(!xbox_RtlTimeFieldsToTime(&f, &timestamp), "timestamp overflow");
    xbox_KeQuerySystemTime(&timestamp);
    check(timestamp > unix_epoch_ticks, "current time uses NT epoch");
}

void floating_point() {
    std::array<uint32_t, 10> saved{};
    saved.front() = saved.back() = ~0u;
    const int original = std::fegetround();
    std::fesetround(FE_DOWNWARD);
    check(!xbox_KeSaveFloatingPointState(&saved[1]) && std::fegetround() == FE_TONEAREST, "save FP");
    check(!xbox_KeRestoreFloatingPointState(&saved[1]) && std::fegetround() == FE_DOWNWARD, "restore FP");
    check(saved.front() == ~0u && saved.back() == ~0u, "FP save exceeded 32 bytes");
    std::fesetround(original);
}

void events() {
    constexpr int64_t zero = 0, short_delay = -10000;
    Event sync{1};
    check(!xbox_KePulseEvent(&sync, 0, 0), "initial state");
    check(xbox_KeWaitForSingleObject(&sync, 0, 0, 0, &zero) == 0x102, "pulse cannot be consumed later");
    check(xbox_KeSetEvent(&sync, 0, 0) == 0 && xbox_KeSetEvent(&sync, 0, 0) == 1, "set previous state");
    check(!xbox_KeWaitForSingleObject(&sync, 0, 0, 0, &zero) &&
          xbox_KeWaitForSingleObject(&sync, 0, 0, 0, &short_delay) == 0x102, "synchronization event resets");
    void* handle{};
    check(!xbox_NtCreateEvent(&handle, nullptr, 0, 1), "create notification event");
    check(!xbox_NtWaitForSingleObject(handle, 0, &zero) && !xbox_NtWaitForSingleObjectEx(handle, 0, 0, &zero),
          "notification event remains signalled");
    check(!xbox_NtClearEvent(handle) && xbox_NtWaitForSingleObject(handle, 0, &zero) == 0x102, "clear event");
    int32_t previous = -1;
    check(!xbox_NtSetEvent(handle, &previous) && previous == 0, "set event handle");
    check(!close_kernel_handle(handle) && xbox_NtSetEvent(handle, nullptr) < 0, "closed event handle");
}

struct InterruptTest {
    int irq, dpc;
    unsigned calls = 0;
};

void __attribute__((stdcall)) deferred(void* object, void* context, void* first, void* second) {
    auto& test = *static_cast<InterruptTest*>(context);
    check(object == &test.dpc && first == &test.irq && second == context, "DPC context lost");
    check(current_irql() == 2, "DPC level");
    ++test.calls;
}

uint8_t __attribute__((stdcall)) service(void* object, void* context) {
    auto& test = *static_cast<InterruptTest*>(context);
    check(object == &test.irq && current_irql() == 5, "ISR object or level lost");
    check(xbox_KeInsertQueueDpc(&test.dpc, object, context), "queue DPC from interrupt");
    return true;
}

void interrupts() {
    InterruptTest test{};
    xbox_KeInitializeInterrupt(&test.irq, reinterpret_cast<void*>(&service), &test, 9, 5, 0, 0);
    xbox_KeInitializeDpc(&test.dpc, reinterpret_cast<void*>(&deferred), &test);
    check(xbox_KeConnectInterrupt(&test.irq) && !xbox_KeConnectInterrupt(&test.irq), "connect once");
    dispatch_interrupt(8);
    dispatch_interrupt(9);
    check(!current_irql() && !test.calls && !xbox_KeInsertQueueDpc(&test.dpc, nullptr, nullptr), "DPC deferred, duplicate rejected");
    dispatch_pending_dpcs();
    check(test.calls == 1 && xbox_KeDisconnectInterrupt(&test.irq), "DPC and disconnect");
    dispatch_interrupt(9);
    check(xbox_KeInsertQueueDpc(&test.dpc, nullptr, nullptr) && xbox_KeRemoveQueueDpc(&test.dpc),
          "remove pending DPC");
    dispatch_pending_dpcs();
    check(test.calls == 1, "removed DPC invoked");
}

void __attribute__((stdcall)) expired(void*, void* context, void*, void*) {
    ++*static_cast<unsigned*>(context);
}

void timers() {
    struct Storage {
        Timer timer{};
        uint32_t guard[6]{};
    } storage;
    auto* timer = &storage.timer;
    storage.guard[0] = 0xABCD1234;
    constexpr int64_t zero = 0;
    xbox_KeInitializeTimerEx(timer, 1);
    check(timer->header.type == 9 && timer->header.size == 10 && storage.guard[0] == 0xABCD1234,
          "timer size or type");
    int dpc;
    unsigned fired = 0;
    xbox_KeInitializeDpc(&dpc, reinterpret_cast<void*>(&expired), &fired);
    check(!xbox_KeSetTimer(timer, -50000, &dpc), "new timer");
    check(xbox_KeSetTimer(timer, -10000, &dpc) && timer->header.inserted, "rearm pending timer");
    dispatch_due_timers(timer->due_time - 1);
    check(xbox_KeWaitForSingleObject(timer, 0, 0, 0, &zero) == 0x102, "premature expiry");
    dispatch_due_timers(timer->due_time);
    check(!timer->header.inserted && !fired && !xbox_KeWaitForSingleObject(timer, 0, 0, 0, &zero) &&
          xbox_KeWaitForSingleObject(timer, 0, 0, 0, &zero) == 0x102, "timer event or auto-reset");
    dispatch_pending_dpcs();
    check(fired == 1 && !xbox_KeCancelTimer(timer), "timer DPC count");
    xbox_KeInitializeTimerEx(timer, 0);
    check(!xbox_KeSetTimerEx(timer, 0, 20, nullptr), "periodic timer");
    const auto due = timer->due_time;
    dispatch_due_timers(due);
    check(timer->header.state && timer->due_time == due + 200000 && xbox_KeCancelTimer(timer),
          "period in milliseconds");
    xbox_KeResetEvent(&timer->header);
    dispatch_due_timers(due + 300000);
    check(!timer->header.state, "cancelled periodic timer still fires");
    update_tick_count(12345678);
    check(xbox_KeTickCount == 1234 && xbox_KeQueryInterruptTime() <= interrupt_ticks(),
          "interrupt and millisecond clock units");
}

void critical_sections() {
    std::array<uint32_t, 8> cs{};
    cs[7] = 1234;
    xbox_RtlInitializeCriticalSection(cs.data());
    check(cs[4] == ~0u && cs[7] == 1234, "critical section layout");
    xbox_RtlEnterCriticalSection(cs.data());
    check(xbox_RtlTryEnterCriticalSection(cs.data()) && cs[5] == 2, "recursive entry");
    std::atomic<bool> tried = false, acquired = false;
    std::thread other([&] {
        check(!xbox_RtlTryEnterCriticalSection(cs.data()), "try-enter must not steal ownership");
        tried = true;
        tried.notify_one();
        xbox_RtlEnterCriticalSection(cs.data());
        acquired = true;
        xbox_RtlLeaveCriticalSection(cs.data());
    });
    tried.wait(false);
    xbox_RtlLeaveCriticalSection(cs.data());
    check(!acquired, "recursive unlock released early");
    xbox_RtlLeaveCriticalSection(cs.data());
    other.join();
    check(acquired && cs[4] == ~0u && !cs[5] && !cs[6], "critical section final state");
}

void __attribute__((stdcall)) worker(void* context) {
    auto& stage = *static_cast<std::atomic<unsigned>*>(context);
    check(stage == 1, "system routine ordering");
    check(xbox_KeGetCurrentIrql() == 0, "child inherited parent IRQL");
    XBOX_KPCR* kpcr;
    asm volatile("movl %%fs:0x18,%0" : "=r"(kpcr));
    check(kpcr && kpcr->Self == kpcr && kpcr->CurrentThreadPtr == current_thread_address(),
          "child FS and KTHREAD identity");
    void* idle;
    asm volatile("movl %%fs:0x20,%0; movl 8(%0),%0" : "=r"(idle));
    check(idle && idle == kpcr->IdleThread && idle != current_thread_address(),
          "processor block idle thread");
    void* fields[4];
    std::memcpy(fields, static_cast<uint8_t*>(kpcr->CurrentThreadPtr) + 0x1C, sizeof(fields));
    check(fields[0] == kpcr->StackBase && fields[1] == kpcr->StackLimit &&
          fields[2] == fields[3] && static_cast<uint8_t*>(fields[3]) + 20 == fields[0],
          "KTHREAD stack and TLS");
    stage = 2;
    xbox_PsTerminateSystemThread(0);
}

void __attribute__((stdcall)) system_start(StartRoutine routine, void* context) {
    auto& stage = *static_cast<std::atomic<unsigned>*>(context);
    stage = 1;
    routine(context);
    stage = 3;
}

unsigned unwind_count = 0;
int __attribute__((cdecl)) unwind_handler(const uint32_t* record, void*, void* ctx, void*) {
    check(record[0] == 0xC0000027 && (record[1] & 2) && ctx, "unwind flags and context");
    ++unwind_count;
    return 1; // ExceptionContinueSearch
}

void unwind() {
    struct Registration {
        void* next;
        decltype(&unwind_handler) handler;
    } frames[2];
    auto* end = reinterpret_cast<void*>(UINTPTR_MAX);
    frames[0] = {&frames[1], unwind_handler};
    frames[1] = {end, unwind_handler};
    asm volatile("movl %0, %%fs:0" : : "r"(frames) : "memory");
    check(xbox_RtlUnwind(&frames[1], nullptr, nullptr, frames) == frames && unwind_count == 1,
          "unwind target and return value");
    void* top;
    asm volatile("movl %%fs:0, %0" : "=r"(top));
    check(top == &frames[1], "target handler must remain linked");
    xbox_RtlUnwind(nullptr, nullptr, nullptr, nullptr);
    asm volatile("movl %%fs:0, %0" : "=r"(top));
    check(top == end && unwind_count == 2, "exit unwind must restore sentinel");
}

void threads() {
    init_xbox_kpcr();
    check(xbox_KeRaiseIrqlToDpcLevel() == 0 && xbox_KfRaiseIrql(7) == 2 &&
          xbox_KeGetCurrentIrql() == 7, "IRQL transitions");
    xbox_KfLowerIrql(1);
    void *handle{}, *id{}, *object{};
    std::atomic<unsigned> stage{0};
    check(!xbox_PsCreateSystemThreadEx(&handle, 0, 12288, 20, &id, worker, &stage, 1, 0, system_start)
          && id && handle, "create suspended thread");
    check(!xbox_ObReferenceObjectByHandle(handle, xbox_PsThreadObjectType, &object) && object,
          "reference thread");
    const auto unique = [](const void* thread) {
        uint32_t value;
        std::memcpy(&value, static_cast<const uint8_t*>(thread) + unique_thread_offset, sizeof(value));
        return value;
    };
    // A recursive lock keyed on this id stops excluding when two threads share it.
    check(unique(object) == reinterpret_cast<uintptr_t>(id) && unique(object) &&
          unique(current_thread_address()) && unique(current_thread_address()) != unique(object),
          "every thread has its own nonzero id");
    check(xbox_KeSetBasePriorityThread(object, 4) == 0 && xbox_KeQueryBasePriorityThread(object) == 4,
          "base priority metadata");
    uint32_t previous{};
    check(!xbox_NtSuspendThread(handle, &previous) && previous == 1, "nested suspend");
    check(!xbox_NtResumeThread(handle, &previous) && previous == 2 && !stage, "one suspension remains");
    constexpr int64_t zero = 0, limit = -20000000;
    check(xbox_NtWaitForSingleObject(handle, 0, &zero) == 0x102, "suspended thread completion");
    check(!xbox_NtResumeThread(handle, &previous) && previous == 1, "resume");
    check(!xbox_NtWaitForSingleObject(handle, 0, &limit) && stage == 2, "termination without returning");
    check(xbox_KeGetCurrentIrql() == 1, "child changed parent IRQL");
    xbox_KfLowerIrql(0);
    check(!close_kernel_handle(handle) && xbox_KeQueryBasePriorityThread(object) == 4, "reference outlives handle");
    xbox_ObfDereferenceObject(object);
    check(xbox_KeQueryBasePriorityThread(object) == 0, "released reference");
}
} // namespace

int main() {
    time_fields();
    floating_point();
    events();
    interrupts();
    timers();
    critical_sections();
    threads();
    unwind();
}
