#include "xodk.hpp"
#include "dispatcher.hpp"
#include "kpcr.hpp"
#include "nt_time.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <utility>

namespace xbe::kernel {
namespace {

using Service = uint8_t (__attribute__((stdcall)) *)(void*, void*);
using Deferred = void (__attribute__((stdcall)) *)(void*, void*, void*, void*);
using Synchronized = uint8_t (__attribute__((stdcall)) *)(void*);

struct Interrupt {
    Service routine;
    void* context;
    uint32_t vector;
    uint8_t irql;
    bool connected;
};
struct Dpc {
    Deferred routine;
    void* context;
};
struct Pending {
    void* object;
    void* arg1;
    void* arg2;
};

std::recursive_mutex interrupt_lock;
std::map<void*, Interrupt> interrupts;
std::mutex queue_lock;
std::map<void*, Dpc> dpcs;
std::deque<Pending> pending;

struct Waiter {
    Event* event;
    std::condition_variable wake;
    bool released = false;
};
std::mutex event_lock;
std::deque<Waiter*> waiters;
std::set<Timer*> timers;

struct ScopedIrql {
    explicit ScopedIrql(uint8_t level) : previous(std::exchange(current_irql(), level)) {}
    ~ScopedIrql() { current_irql() = previous; }
    uint8_t previous;
};

int32_t signal_locked(Event* event, bool pulse) {
    if (!event) return 0;
    const int32_t previous = event->state;
    event->state = pulse ? 0 : 1;
    for (auto* waiter : waiters) {
        if (waiter->event != event || waiter->released) continue;
        waiter->released = true;
        waiter->wake.notify_one();
        if (event->type & 1) {
            event->state = 0;
            break;
        }
    }
    return previous;
}

} // namespace

extern "C" void __attribute__((stdcall)) xbox_KeInitializeInterrupt(
    void* object, void* service, void* context, uint32_t vector, uint8_t irql, uint32_t, uint8_t) {
    std::lock_guard lock(interrupt_lock);
    interrupts[object] = {reinterpret_cast<Service>(service), context, vector, irql, false};
}

extern "C" uint8_t __attribute__((stdcall)) xbox_KeConnectInterrupt(void* object) {
    std::lock_guard lock(interrupt_lock);
    auto it = interrupts.find(object);
    if (it == interrupts.end() || !it->second.routine || it->second.connected) return false;
    it->second.connected = true;
    return true;
}

extern "C" uint8_t __attribute__((stdcall)) xbox_KeDisconnectInterrupt(void* object) {
    std::lock_guard lock(interrupt_lock);
    auto it = interrupts.find(object);
    if (it == interrupts.end() || !it->second.connected) return false;
    it->second.connected = false;
    return true;
}

extern "C" uint8_t __attribute__((stdcall)) xbox_KeSynchronizeExecution(
    void* object, void* routine, void* context) {
    std::lock_guard lock(interrupt_lock);
    if (!routine || !interrupts.contains(object)) return false;
    ScopedIrql irql(interrupts.at(object).irql);
    return reinterpret_cast<Synchronized>(routine)(context);
}

void clear_event(Event& event) {
    xbox_KeResetEvent(&event);
}

extern "C" void __attribute__((stdcall)) xbox_KeInitializeEvent(Event* event, uint32_t type, uint8_t state) {
    if (!event || type > 1) return;
    std::lock_guard lock(event_lock);
    *event = Event{static_cast<uint8_t>(type)};
    event->state = state != 0;
    const auto head = reinterpret_cast<uintptr_t>(event->wait_list);
    event->wait_list[0] = event->wait_list[1] = head;
}

extern "C" int32_t __attribute__((stdcall)) xbox_KeResetEvent(Event* event) {
    if (!event) return 0;
    std::lock_guard lock(event_lock);
    return std::exchange(event->state, 0);
}

extern "C" void __attribute__((stdcall)) xbox_KeInitializeTimerEx(Timer* timer, uint32_t type) {
    if (!timer || type > 1) return;
    std::lock_guard lock(event_lock);
    timers.erase(timer);
    *timer = {};
    timer->header.type = 8 + type;
    timer->header.size = sizeof(Timer) / 4;
    const auto head = reinterpret_cast<uintptr_t>(timer->header.wait_list);
    timer->header.wait_list[0] = timer->header.wait_list[1] = head;
}

extern "C" uint8_t __attribute__((stdcall)) xbox_KeSetTimerEx(
    Timer* timer, int64_t due, int32_t period, void* dpc) {
    if (!timer || period < 0) return 0;
    // Absolute timestamps use the NT epoch. Keep scheduling on the monotonic clock.
    uint64_t delay = 0 - static_cast<uint64_t>(due);
    if (due >= 0) {
        int64_t wall;
        xbox_KeQuerySystemTime(&wall);
        delay = due > wall ? due - wall : 0;
    }
    std::lock_guard lock(event_lock);
    const uint8_t previous = timer->header.inserted;
    timer->header.state = 0;
    timer->header.absolute = due >= 0;
    timer->header.inserted = 1;
    timer->due_time = interrupt_ticks() + delay;
    timer->period = period;
    timer->dpc = dpc;
    timers.insert(timer);
    return previous;
}

extern "C" uint8_t __attribute__((stdcall)) xbox_KeSetTimer(Timer* timer, int64_t due, void* dpc) {
    return xbox_KeSetTimerEx(timer, due, 0, dpc);
}

extern "C" uint8_t __attribute__((stdcall)) xbox_KeCancelTimer(Timer* timer) {
    if (!timer) return 0;
    std::lock_guard lock(event_lock);
    timers.erase(timer);
    return std::exchange(timer->header.inserted, 0);
}

void dispatch_due_timers(uint64_t now) {
    std::lock_guard lock(event_lock);
    for (auto it = timers.begin(); it != timers.end();) {
        auto& timer = **it;
        if (now < timer.due_time) {
            ++it;
            continue;
        }
        signal_locked(&timer.header, false);
        if (timer.period > 0) {
            timer.due_time = now + static_cast<uint64_t>(timer.period) * 10000;
            ++it;
        } else {
            timer.header.inserted = 0;
            it = timers.erase(it);
        }
        if (timer.dpc) {
            int64_t wall;
            xbox_KeQuerySystemTime(&wall);
            xbox_KeInsertQueueDpc(timer.dpc, reinterpret_cast<void*>(static_cast<uint32_t>(wall)),
                                  reinterpret_cast<void*>(static_cast<uint32_t>(wall >> 32)));
        }
    }
}

void dispatch_interrupt(uint32_t vector) {
    std::lock_guard lock(interrupt_lock);
    for (const auto& [object, irq] : interrupts) {
        if (!irq.connected || irq.vector != vector) continue;
        ScopedIrql level(irq.irql);
        if (irq.routine(object, irq.context)) break;
    }
}

extern "C" void __attribute__((stdcall)) xbox_KeInitializeDpc(
    void* object, void* routine, void* context) {
    std::lock_guard lock(queue_lock);
    dpcs[object] = {reinterpret_cast<Deferred>(routine), context};
}

extern "C" uint8_t __attribute__((stdcall)) xbox_KeInsertQueueDpc(void* object, void* a, void* b) {
    std::lock_guard lock(queue_lock);
    if (!dpcs.contains(object) || !dpcs.at(object).routine) return false;
    for (const auto& item : pending) if (item.object == object) return false;
    pending.push_back({object, a, b});
    return true;
}

extern "C" uint8_t __attribute__((stdcall)) xbox_KeRemoveQueueDpc(void* object) {
    std::lock_guard lock(queue_lock);
    return std::erase_if(pending, [=](const auto& item) { return item.object == object; }) != 0;
}

void dispatch_pending_dpcs() {
    for (unsigned budget = 0; budget < 64; ++budget) {
        std::unique_lock lock(queue_lock);
        if (pending.empty()) break;
        const auto item = pending.front();
        pending.pop_front();
        const auto dpc = dpcs.at(item.object);
        lock.unlock();
        ScopedIrql level(2);
        dpc.routine(item.object, dpc.context, item.arg1, item.arg2);
    }
}

extern "C" int32_t __attribute__((stdcall)) xbox_KeSetEvent(void* object, int32_t, uint8_t) {
    std::lock_guard lock(event_lock);
    return signal_locked(static_cast<Event*>(object), false);
}

extern "C" int32_t __attribute__((stdcall)) xbox_KePulseEvent(void* object, int32_t, uint8_t) {
    std::lock_guard lock(event_lock);
    return signal_locked(static_cast<Event*>(object), true);
}

extern "C" int32_t __attribute__((stdcall)) xbox_KeWaitForSingleObject(
    void* object, uint32_t, uint32_t, uint8_t, const int64_t* timeout) {
    using namespace std::chrono;
    auto* event = static_cast<Event*>(object);
    if (!event || (event->type != 5 && (event->type & ~9u))) return static_cast<int32_t>(0xC0000024);
    std::unique_lock lock(event_lock);
    if (event->state > 0) {
        if (event->type == 5) --event->state;
        else if (event->type & 1) event->state = 0;
        return 0;
    }
    if (timeout && !*timeout) return 0x102;
    Waiter waiter{event, {}};
    waiters.push_back(&waiter);
    const auto ready = [&] { return waiter.released; };
    if (!timeout) waiter.wake.wait(lock, ready);
    else if (*timeout < 0) waiter.wake.wait_for(lock, microseconds(-(*timeout / 10)), ready);
    else {
        constexpr int64_t epoch_us = 11644473600000000LL;
        const auto deadline = sys_time<microseconds>(microseconds(*timeout / 10 - epoch_us));
        waiter.wake.wait_until(lock, deadline, ready);
    }
    std::erase(waiters, &waiter);
    return waiter.released ? 0 : 0x102; // STATUS_TIMEOUT
}


extern "C" void STD xbox_KeInitializeSemaphore(Semaphore* sem, int32_t count, int32_t limit) {
    std::lock_guard lock(event_lock);
    *sem = Semaphore{Event{5}, limit};
    sem->header.size = 5;
    sem->header.state = count;
    auto list = reinterpret_cast<uintptr_t>(sem->header.wait_list);
    sem->header.wait_list[0] = sem->header.wait_list[1] = list;
}

extern "C" int32_t STD xbox_KeReleaseSemaphore(Semaphore* sem, int32_t, int32_t count, uint8_t) {
    std::lock_guard lock(event_lock);
    auto& event = sem->header;
    const int32_t previous = event.state;
    if (count <= 0 || count > sem->limit - previous) return static_cast<int32_t>(0xC0000047);
    event.state += count;
    for (auto* waiter : waiters) {
        if (!event.state) break;
        if (waiter->event != &event || waiter->released) continue;
        --event.state;
        waiter->released = true;
        waiter->wake.notify_one();
    }
    return previous;
}

} // namespace xbe::kernel
