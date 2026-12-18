#include "../kernel.hpp"
#include "ke.hpp"
#include "kpcr.hpp"
#include <utility>
#include <unistd.h>
#include <cstdio>
#include <cfenv>
#include <cstring>

extern "C" {
    uint8_t launch_data_page_buffer[4096];
    void* xbox_LaunchDataPage = launch_data_page_buffer;
}

extern "C" uint8_t __attribute__((stdcall)) xbox_KeGetCurrentIrql() {
    xbe::record_kernel_call(103);
    return xbe::kernel::current_irql();
}

extern "C" uint8_t __attribute__((stdcall)) xbox_KeRaiseIrqlToDpcLevel() {
    xbe::record_kernel_call(129);
    return std::exchange(xbe::kernel::current_irql(), 2);
}

extern "C" void __attribute__((__stdcall__)) xbox_KeStallExecutionProcessor(uint32_t MicroSeconds) {
    xbe::record_kernel_call(151);
    // printf("[KERNEL] KeStallExecutionProcessor(MicroSeconds: %u)\n", MicroSeconds);
    usleep(MicroSeconds);
}

extern "C" void __attribute__((fastcall)) xbox_KfLowerIrql(uint8_t level) {
    xbe::record_kernel_call(161);
    xbe::kernel::current_irql() = level;
}

extern "C" uint8_t __attribute__((fastcall)) xbox_KfRaiseIrql(uint8_t level) {
    xbe::record_kernel_call(160);
    return std::exchange(xbe::kernel::current_irql(), level);
}

// The guest's opaque save area is 32 bytes. On i386, fenv_t holds the
// x87 control/status environment and the remaining word holds SSE state.
struct FloatingEnvironment {
    std::fenv_t x87;
    uint32_t mxcsr;
};
static_assert(sizeof(FloatingEnvironment) == 32);

extern "C" int32_t __attribute__((stdcall)) xbox_KeSaveFloatingPointState(void* area) {
    xbe::record_kernel_call(142);
    if (!area) return static_cast<int32_t>(0xC000000D);
    FloatingEnvironment env{};
    asm volatile("stmxcsr %0" : "=m"(env.mxcsr));
    if (std::fegetenv(&env.x87)) return static_cast<int32_t>(0xC0000001);
    std::memcpy(area, &env, sizeof(env));
    return std::fesetenv(FE_DFL_ENV) ? static_cast<int32_t>(0xC0000001) : 0;
}

extern "C" int32_t __attribute__((stdcall)) xbox_KeRestoreFloatingPointState(const void* area) {
    xbe::record_kernel_call(139);
    if (!area) return static_cast<int32_t>(0xC000000D);
    FloatingEnvironment env;
    std::memcpy(&env, area, sizeof(env));
    if (env.mxcsr & ~0xFFFFu) return static_cast<int32_t>(0xC000000D);
    if (std::fesetenv(&env.x87)) return static_cast<int32_t>(0xC0000001);
    asm volatile("ldmxcsr %0" : : "m"(env.mxcsr));
    return 0;
}
