#pragma once

#include <cstdint>

namespace xbe::kernel {

// Gregorian UTC calendar. Weekday 0 is Sunday.
struct TimeFields {
    int16_t year, month, day;
    int16_t hour, minute, second, milliseconds, weekday;
};
static_assert(sizeof(TimeFields) == 16);

inline constexpr int64_t unix_epoch_ticks = 116444736000000000LL;
inline constexpr int64_t ticks_per_second = 10000000;

uint64_t interrupt_ticks();
void update_tick_count(uint64_t now);

extern "C" {
extern uint32_t xbox_KeTickCount;
uint64_t __attribute__((stdcall)) xbox_KeQueryInterruptTime();
void __attribute__((stdcall)) xbox_KeQuerySystemTime(int64_t* time);
void __attribute__((stdcall)) xbox_RtlTimeToTimeFields(const int64_t* time, TimeFields* fields);
uint8_t __attribute__((stdcall)) xbox_RtlTimeFieldsToTime(const TimeFields* fields, int64_t* time);
}

} // namespace xbe::kernel
