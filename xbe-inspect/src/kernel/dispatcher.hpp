#pragma once

#include <cstdint>

namespace xbe::kernel {

struct Event {
    uint8_t type = 0;
    uint8_t absolute = 0, size = 4, inserted = 0;
    int32_t state = 0;
    uint32_t wait_list[2]{};
};

static_assert(sizeof(Event) == 16);

struct Timer {
    Event header;
    uint64_t due_time;
    uint32_t links[2];
    void* dpc;
    int32_t period;
};
static_assert(sizeof(Timer) == 40);

void dispatch_due_timers(uint64_t now);
void clear_event(Event& event);
void dispatch_interrupt(uint32_t vector);
void dispatch_pending_dpcs();

extern "C" {
void __attribute__((stdcall)) xbox_KeInitializeTimerEx(Timer*, uint32_t);
uint8_t __attribute__((stdcall)) xbox_KeSetTimer(Timer*, int64_t, void*);
uint8_t __attribute__((stdcall)) xbox_KeSetTimerEx(Timer*, int64_t, int32_t, void*);
uint8_t __attribute__((stdcall)) xbox_KeCancelTimer(Timer*);
void __attribute__((stdcall)) xbox_KeInitializeEvent(Event*, uint32_t, uint8_t);
int32_t __attribute__((stdcall)) xbox_KeResetEvent(Event*);
void __attribute__((stdcall)) xbox_KeInitializeDpc(void*, void*, void*);
uint8_t __attribute__((stdcall)) xbox_KeInsertQueueDpc(void*, void*, void*);
uint8_t __attribute__((stdcall)) xbox_KeRemoveQueueDpc(void*);
void __attribute__((stdcall)) xbox_KeInitializeInterrupt(void*, void*, void*, uint32_t,
                                                      uint8_t, uint32_t, uint8_t);
uint8_t __attribute__((stdcall)) xbox_KeConnectInterrupt(void*);
uint8_t __attribute__((stdcall)) xbox_KeDisconnectInterrupt(void*);
uint8_t __attribute__((stdcall)) xbox_KeSynchronizeExecution(void*, void*, void*);
int32_t __attribute__((stdcall)) xbox_KeSetEvent(void*, int32_t, uint8_t);
int32_t __attribute__((stdcall)) xbox_KePulseEvent(void*, int32_t, uint8_t);
int32_t __attribute__((stdcall)) xbox_KeWaitForSingleObject(void*, uint32_t, uint32_t,
                                                        uint8_t, const int64_t*);
}

} // namespace xbe::kernel
