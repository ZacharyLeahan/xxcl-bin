#include "nt_time.hpp"
#include "../kernel.hpp"

#include <atomic>
#include <chrono>
#include <limits>

namespace xbe::kernel {
using namespace std::chrono;
using ticks = duration<int64_t, std::ratio<1, ticks_per_second>>;

static const auto boot_time = steady_clock::now();
uint32_t xbox_KeTickCount = 0;

uint64_t interrupt_ticks() {
    return duration_cast<ticks>(steady_clock::now() - boot_time).count();
}

void update_tick_count(uint64_t now) {
    std::atomic_ref(xbox_KeTickCount).store(now / 10000, std::memory_order_relaxed);
}

extern "C" uint64_t __attribute__((stdcall)) xbox_KeQueryInterruptTime() {
    record_kernel_call(125);
    return interrupt_ticks();
}

extern "C" void __attribute__((stdcall)) xbox_KeQuerySystemTime(int64_t* time) {
    record_kernel_call(128);
    if (!time) return;
    const auto now = system_clock::now().time_since_epoch();
    *time = duration_cast<ticks>(now).count() + unix_epoch_ticks;
}

extern "C" void __attribute__((stdcall)) xbox_RtlTimeToTimeFields(const int64_t* time, TimeFields* fields) {
    record_kernel_call(305);
    if (!time || !fields || *time < 0) return;
    const sys_time<ticks> timestamp(ticks(*time - unix_epoch_ticks));
    const auto date = floor<days>(timestamp);
    const year_month_day ymd(date);
    const hh_mm_ss clock(floor<milliseconds>(timestamp - date));
    fields->year = int(ymd.year());
    fields->month = unsigned(ymd.month());
    fields->day = unsigned(ymd.day());
    fields->hour = clock.hours().count();
    fields->minute = clock.minutes().count();
    fields->second = clock.seconds().count();
    fields->milliseconds = clock.subseconds().count();
    fields->weekday = weekday(date).c_encoding();
}

extern "C" uint8_t __attribute__((stdcall)) xbox_RtlTimeFieldsToTime(const TimeFields* f, int64_t* time) {
    record_kernel_call(304);
    if (!f || !time || f->year < 1601 || f->month < 1 || f->month > 12 ||
        f->day < 1 || f->day > 31 || f->hour < 0 || f->hour > 23 ||
        f->minute < 0 || f->minute > 59 || f->second < 0 || f->second > 59 ||
        f->milliseconds < 0 || f->milliseconds > 999) return false;
    const auto ymd = year(f->year) / f->month / f->day;
    if (!ymd.ok()) return false;
    const auto date = sys_days(ymd) - sys_days(year(1601) / January / 1);
    const auto elapsed = date + hours(f->hour) + minutes(f->minute) + seconds(f->second)
                         + milliseconds(f->milliseconds);
    if (elapsed > duration_cast<milliseconds>(ticks::max())) return false;
    *time = duration_cast<ticks>(elapsed).count();
    return true;
}
} // namespace xbe::kernel
