#include "xodk.hpp"
#include "nt_time.hpp"
#include "dispatcher.hpp"
#include "exports.hpp"
#include "handles.hpp"
#include "xbox_krnl_exports.hpp"
#include "rtl.hpp"
#include "ps.hpp"
#include "ex.hpp"
#include "ke.hpp"
#include "io.hpp"
#include "mm.hpp"
#include "hal.hpp"
#include "xe.hpp"
#include <unordered_map>
#include <cstdio>

namespace xbe {
namespace kernel {

static std::unordered_map<uint32_t, void*> kernel_exports = {

    {335, reinterpret_cast<void*>(&xbox_XcSHAInit)},
    {336, reinterpret_cast<void*>(&xbox_XcSHAUpdate)},
    {337, reinterpret_cast<void*>(&xbox_XcSHAFinal)},
    {340, reinterpret_cast<void*>(&xbox_XcHMAC)},
    {253, reinterpret_cast<void*>(&xbox_PhyInitialize)},
    {252, reinterpret_cast<void*>(&xbox_PhyGetLinkState)},
    {360, reinterpret_cast<void*>(&xbox_HalInitiateShutdown)},
    {50, reinterpret_cast<void*>(&xbox_HalWriteSMBusValue)},
    {45, reinterpret_cast<void*>(&xbox_HalReadSMBusValue)},
    {29, reinterpret_cast<void*>(&xbox_ExSaveNonVolatileSetting)},
    {181, reinterpret_cast<void*>(&xbox_MmQueryStatistics)},
    {322, xbox_XboxHardwareInfo},
    {324, xbox_XboxKrnlVersion},
    {326, &xbox_XeImageFileName},
    {203, reinterpret_cast<void*>(&xbox_NtOpenSymbolicLinkObject)},
    {215, reinterpret_cast<void*>(&xbox_NtQuerySymbolicLinkObject)},
    {210, reinterpret_cast<void*>(&xbox_NtQueryFullAttributesFile)},
    {8, reinterpret_cast<void*>(&xbox_DbgPrint)},
    {363, reinterpret_cast<void*>(&xbox_RtlVsnprintf)},
    {51, reinterpret_cast<void*>(&xbox_InterlockedCompareExchange)},
    {52, reinterpret_cast<void*>(&xbox_InterlockedDecrement)},
    {53, reinterpret_cast<void*>(&xbox_InterlockedIncrement)},
    {57, reinterpret_cast<void*>(&xbox_InterlockedPopEntrySList)},
    {58, reinterpret_cast<void*>(&xbox_InterlockedPushEntrySList)},
    {238, reinterpret_cast<void*>(&xbox_NtYieldExecution)},
    {104, reinterpret_cast<void*>(&xbox_KeGetCurrentThread)},
    {99, reinterpret_cast<void*>(&xbox_KeDelayExecutionThread)},
    {126, reinterpret_cast<void*>(&xbox_KeQueryPerformanceCounter)},
    {127, reinterpret_cast<void*>(&xbox_KeQueryPerformanceFrequency)},
    {193, reinterpret_cast<void*>(&xbox_NtCreateSemaphore)},
    {222, reinterpret_cast<void*>(&xbox_NtReleaseSemaphore)},
    {205, reinterpret_cast<void*>(&xbox_NtPulseEvent)},
    {112, reinterpret_cast<void*>(&xbox_KeInitializeSemaphore)},
    {132, reinterpret_cast<void*>(&xbox_KeReleaseSemaphore)},
    {198, reinterpret_cast<void*>(&xbox_NtFlushBuffersFile)},
    {226, reinterpret_cast<void*>(&xbox_NtSetInformationFile)},
    {217, reinterpret_cast<void*>(&xbox_NtQueryVirtualMemory)},
    {1, reinterpret_cast<void*>(&xbox_AvGetSavedDataAddress)},
    {3, reinterpret_cast<void*>(&xbox_AvSetDisplayMode)},
    {4, reinterpret_cast<void*>(&xbox_AvSetSavedDataAddress)},
    {2, reinterpret_cast<void*>(&xbox_AvSendTVEncoderOption)},
    {14, reinterpret_cast<void*>(&xbox_ExAllocatePool)},
    {15, reinterpret_cast<void*>(&xbox_ExAllocatePoolWithTag)},
    {17, reinterpret_cast<void*>(&xbox_ExFreePool)},
    {23, reinterpret_cast<void*>(&xbox_ExQueryPoolBlockSize)},
    {65, reinterpret_cast<void*>(&xbox_IoCreateDevice)},
    {97, reinterpret_cast<void*>(&xbox_KeCancelTimer)},
    {108, reinterpret_cast<void*>(&xbox_KeInitializeEvent)},
    {125, reinterpret_cast<void*>(&xbox_KeQueryInterruptTime)},
    {138, reinterpret_cast<void*>(&xbox_KeResetEvent)},
    {150, reinterpret_cast<void*>(&xbox_KeSetTimerEx)},
    {156, &xbox_KeTickCount},
    {103, reinterpret_cast<void*>(&xbox_KeGetCurrentIrql)},
    {123, reinterpret_cast<void*>(&xbox_KePulseEvent)},
    {128, reinterpret_cast<void*>(&xbox_KeQuerySystemTime)},
    {129, reinterpret_cast<void*>(&xbox_KeRaiseIrqlToDpcLevel)},
    {151, reinterpret_cast<void*>(&xbox_KeStallExecutionProcessor)},
    {160, reinterpret_cast<void*>(&xbox_KfRaiseIrql)},
    {161, reinterpret_cast<void*>(&xbox_KfLowerIrql)},
    {173, reinterpret_cast<void*>(&xbox_MmGetPhysicalAddress)},
    {175, reinterpret_cast<void*>(&xbox_MmLockUnlockBufferPages)},
    {180, reinterpret_cast<void*>(&xbox_MmQueryAllocationSize)},

    {24,  reinterpret_cast<void*>(&xbox_ExQueryNonVolatileSetting)},
    {44, reinterpret_cast<void*>(&xbox_HalGetInterruptVector)},
    {46, reinterpret_cast<void*>(&xbox_HalReadWritePCISpace)},
    {47, reinterpret_cast<void*>(&xbox_HalRegisterShutdownNotification)},
    {49, reinterpret_cast<void*>(&xbox_HalReturnToFirmware)},
    {107, reinterpret_cast<void*>(&xbox_KeInitializeDpc)},
    {113, reinterpret_cast<void*>(&xbox_KeInitializeTimerEx)},
    {139, reinterpret_cast<void*>(&xbox_KeRestoreFloatingPointState)},
    {142, reinterpret_cast<void*>(&xbox_KeSaveFloatingPointState)},
    {145, reinterpret_cast<void*>(&xbox_KeSetEvent)},
    {100, reinterpret_cast<void*>(&xbox_KeDisconnectInterrupt)},
    {119, reinterpret_cast<void*>(&xbox_KeInsertQueueDpc)},
    {137, reinterpret_cast<void*>(&xbox_KeRemoveQueueDpc)},
    {153, reinterpret_cast<void*>(&xbox_KeSynchronizeExecution)},
    {159, reinterpret_cast<void*>(&xbox_KeWaitForSingleObject)},
    {149, reinterpret_cast<void*>(&xbox_KeSetTimer)},
    {164, reinterpret_cast<void*>(&xbox_LaunchDataPage)},
    {165, reinterpret_cast<void*>(&xbox_MmAllocateContiguousMemory)},
    {166, reinterpret_cast<void*>(&xbox_MmAllocateContiguousMemoryEx)},
    {171, reinterpret_cast<void*>(&xbox_MmFreeContiguousMemory)},
    {178, reinterpret_cast<void*>(&xbox_MmPersistContiguousMemory)},
    {184, reinterpret_cast<void*>(&xbox_NtAllocateVirtualMemory)},
    {196, reinterpret_cast<void*>(&xbox_NtDeviceIoControlFile)},
    {199, reinterpret_cast<void*>(&xbox_NtFreeVirtualMemory)},
    {202, reinterpret_cast<void*>(&xbox_NtOpenFile)},
    {218, reinterpret_cast<void*>(&xbox_NtQueryVolumeInformationFile)},
    {186, reinterpret_cast<void*>(&xbox_NtClearEvent)},
    {187, reinterpret_cast<void*>(&xbox_NtClose)},
    {190, reinterpret_cast<void*>(&xbox_NtCreateFile)},
    {207, reinterpret_cast<void*>(&xbox_NtQueryDirectoryFile)},
    {211, reinterpret_cast<void*>(&xbox_NtQueryInformationFile)},
    {236, reinterpret_cast<void*>(&xbox_NtWriteFile)},
    {219, reinterpret_cast<void*>(&xbox_NtReadFile)},
    {124, reinterpret_cast<void*>(&xbox_KeQueryBasePriorityThread)},
    {143, reinterpret_cast<void*>(&xbox_KeSetBasePriorityThread)},
    {144, reinterpret_cast<void*>(&xbox_KeSetDisableBoostThread)},
    {189, reinterpret_cast<void*>(&xbox_NtCreateEvent)},
    {225, reinterpret_cast<void*>(&xbox_NtSetEvent)},
    {233, reinterpret_cast<void*>(&xbox_NtWaitForSingleObject)},
    {234, reinterpret_cast<void*>(&xbox_NtWaitForSingleObjectEx)},
    {231, reinterpret_cast<void*>(&xbox_NtSuspendThread)},
    {224, reinterpret_cast<void*>(&xbox_NtResumeThread)},
    {246, reinterpret_cast<void*>(&xbox_ObReferenceObjectByHandle)},
    {250, reinterpret_cast<void*>(&xbox_ObfDereferenceObject)},
    {259, xbox_PsThreadObjectType},
    {258, reinterpret_cast<void*>(&xbox_PsTerminateSystemThread)},
    {255, reinterpret_cast<void*>(&xbox_PsCreateSystemThreadEx)},
    {277, reinterpret_cast<void*>(&xbox_RtlEnterCriticalSection)},
    {268, reinterpret_cast<void*>(&xbox_RtlCompareMemory)},
    {306, reinterpret_cast<void*>(&xbox_RtlTryEnterCriticalSection)},
    {294, reinterpret_cast<void*>(&xbox_RtlLeaveCriticalSection)},
    {279, reinterpret_cast<void*>(&xbox_RtlEqualString)},
    {289, reinterpret_cast<void*>(&xbox_RtlInitAnsiString)},
    {291, reinterpret_cast<void*>(&xbox_RtlInitializeCriticalSection)},
    {312, reinterpret_cast<void*>(&xbox_RtlUnwind)},
    {304, reinterpret_cast<void*>(&xbox_RtlTimeFieldsToTime)},
    {305, reinterpret_cast<void*>(&xbox_RtlTimeToTimeFields)},
    {300, reinterpret_cast<void*>(&xbox_RtlMultiByteToUnicodeSize)}, // TODO: check if actually implemented
    {301, reinterpret_cast<void*>(&xbox_RtlNtStatusToDosError)},
    {302, reinterpret_cast<void*>(&xbox_RtlRaiseException)}, // TODO: check if actually implemented
    {69, reinterpret_cast<void*>(&xbox_IoDeleteSymbolicLink)},
    {67, reinterpret_cast<void*>(&xbox_IoCreateSymbolicLink)},
    {327, reinterpret_cast<void*>(&xbox_XeLoadSection)},
    {328, reinterpret_cast<void*>(&xbox_XeUnloadSection)},
    {98, reinterpret_cast<void*>(&xbox_KeConnectInterrupt)},
    {109, reinterpret_cast<void*>(&xbox_KeInitializeInterrupt)},
    {168, reinterpret_cast<void*>(&xbox_MmClaimGpuInstanceMemory)}
};

void* get_kernel_export(uint32_t ordinal) {
    auto it = kernel_exports.find(ordinal);
    if (it != kernel_exports.end()) {
        return it->second;
    }
    return nullptr;
}

const char* get_kernel_export_name(uint32_t ordinal) {
    if (ordinal < 400) {
        return xbox_krnl_names[ordinal];
    }
    return "Unknown";
}

} // namespace kernel
} // namespace xbe
