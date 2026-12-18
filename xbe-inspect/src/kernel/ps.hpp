#pragma once

#include <cstdint>

namespace xbe::kernel {
using StartRoutine = void (__attribute__((stdcall)) *)(void*);
using SystemRoutine = void (__attribute__((stdcall)) *)(StartRoutine, void*);

extern "C" {
int32_t __attribute__((stdcall)) xbox_PsCreateSystemThreadEx(
    void** handle, uint32_t extension_size, uint32_t stack_size, uint32_t tls_size,
    void** thread_id, StartRoutine start, void* context, uint8_t suspended,
    uint8_t debugger_thread, SystemRoutine system);
[[noreturn]] void __attribute__((stdcall)) xbox_PsTerminateSystemThread(int32_t status);
}
} // namespace xbe::kernel
