#pragma once
#include <cstdint>

namespace xbe {
namespace kernel {

#pragma pack(push, 1)
struct XBOX_KPCR {
    void* NtTib;               // 0x00: ExceptionList
    void* StackBase;           // 0x04
    void* StackLimit;          // 0x08
    void* SubSystemTib;        // 0x0C
    void* FiberData;           // 0x10
    void* ArbitraryUserPointer;// 0x14
    XBOX_KPCR* Self;           // 0x18: fs:[0x18] KPCR Self Pointer
    void* PCRB;                // 0x1C
    void* ProcessorBlock;      // 0x20: address of the embedded PRCB
    uint8_t Irql;              // 0x24: fs:[0x24] Current IRQL (0 = PASSIVE_LEVEL)
    uint8_t Padding[3];        // 0x25-0x27
    void* CurrentThreadPtr;    // 0x28: fs:[0x28] PKTHREAD pointer
    void* NextThread;          // 0x2C
    void* IdleThread;          // 0x30: PRCB + 8
};
#pragma pack(pop)

void init_xbox_kpcr();
void* current_thread_address();
// ETHREAD.UniqueThread. Guest runtimes key recursive locks on it and use zero
// for "unowned", so every thread, including the boot thread, needs its own
// nonzero id. A shared zero id makes each such lock look already held by the
// caller and removes all exclusion.
constexpr uint32_t unique_thread_offset = 0x12C;
uint32_t assign_thread_id(uint8_t* thread);
uint8_t& current_irql();
void initialize_thread_kpcr(XBOX_KPCR& kpcr, uint8_t* thread, uint8_t* base,
                            uint8_t* limit, uint8_t* tls);
void install_kpcr(XBOX_KPCR& kpcr);

} // namespace kernel
} // namespace xbe
