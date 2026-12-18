#pragma once
#include <cstdint>

extern "C" {
    int32_t __attribute__((stdcall)) xbox_KeSaveFloatingPointState(void*);
    int32_t __attribute__((stdcall)) xbox_KeRestoreFloatingPointState(const void*);
    uint8_t __attribute__((stdcall)) xbox_KeRaiseIrqlToDpcLevel();
    uint8_t __attribute__((stdcall)) xbox_KeGetCurrentIrql();
    extern void* xbox_LaunchDataPage;
    void __attribute__((__stdcall__)) xbox_KeStallExecutionProcessor(uint32_t MicroSeconds);

    void __attribute__((fastcall)) xbox_KfLowerIrql(uint8_t level);
    uint8_t __attribute__((fastcall)) xbox_KfRaiseIrql(uint8_t level);

}


