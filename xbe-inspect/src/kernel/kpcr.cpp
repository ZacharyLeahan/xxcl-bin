#include "kpcr.hpp"
#include <sys/syscall.h>
#include <unistd.h>
#include <asm/ldt.h>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <atomic>

namespace xbe {
namespace kernel {

static thread_local XBOX_KPCR* current_kpcr = nullptr;

void* current_thread_address() {
    return current_kpcr ? current_kpcr->CurrentThreadPtr : static_cast<void*>(&current_kpcr);
}

uint32_t assign_thread_id(uint8_t* thread) {
    static std::atomic<uint32_t> next{4};
    const uint32_t id = next.fetch_add(4);
    std::memcpy(thread + unique_thread_offset, &id, sizeof(id));
    return id;
}

uint8_t& current_irql() {
    static thread_local uint8_t passive = 0;
    return current_kpcr ? current_kpcr->Irql : passive;
}

void initialize_thread_kpcr(XBOX_KPCR& kpcr, uint8_t* thread, uint8_t* base,
                            uint8_t* limit, uint8_t* tls) {
    kpcr = {};
    kpcr.NtTib = reinterpret_cast<void*>(UINTPTR_MAX);
    kpcr.Self = &kpcr;
    kpcr.StackBase = base;
    kpcr.StackLimit = limit;
    // XODK reads PRCB->IdleThread->KernelTime for the CPU usage display.
    // No emulated idle scheduler yet. Its cumulative idle ticks stay zero.
    alignas(16) static uint8_t idle_thread[0x2000]{};
    kpcr.ProcessorBlock = &kpcr.CurrentThreadPtr;
    kpcr.CurrentThreadPtr = thread;
    kpcr.IdleThread = idle_thread;
    // KTHREAD StackBase, StackLimit, KernelStack and TlsData.
    void* fields[]{base, limit, tls ? tls : base, tls};
    std::memcpy(thread + 0x1C, fields, sizeof(fields));
    install_kpcr(kpcr);
}

void init_xbox_kpcr() {
    static XBOX_KPCR boot_kpcr{};
    alignas(16) static uint8_t boot_thread[0x2000]{};
    alignas(16) static uint8_t stack[0x10000]{};
    assign_thread_id(boot_thread);
    initialize_thread_kpcr(boot_kpcr, boot_thread, stack + sizeof(stack), stack, nullptr);
}

void install_kpcr(XBOX_KPCR& kpcr) {
    current_kpcr = &kpcr;
    struct user_desc u_info;
    memset(&u_info, 0, sizeof(u_info));
    // Linux copies the parent's three TLS descriptors into each new thread.
    // Reprogram the same FS slot in that thread, leaving glibc's GS alone.
    static unsigned int fs_slot = UINT32_MAX;
    u_info.entry_number = fs_slot;
    u_info.base_addr = (unsigned long)&kpcr;
    u_info.limit = 0xFFFFF; // 4GB veya yeterli alan
    u_info.seg_32bit = 1;
    u_info.contents = 0;    // Veri segmenti
    u_info.read_exec_only = 0;
    u_info.limit_in_pages = 1;
    u_info.seg_not_present = 0;
    u_info.useable = 1;

    int res = syscall(SYS_set_thread_area, &u_info);
    if (res != 0) {
        perror("[KPCR ERROR] set_thread_area basarisiz");
        exit(1);
    }

    if (fs_slot == UINT32_MAX) fs_slot = u_info.entry_number;
    // Segment selector hesabı: (entry_number * 8) | 3 (RPL=3 user mode)
    unsigned int fs_selector = (u_info.entry_number << 3) | 3;
    asm volatile("movw %w0, %%fs" : : "r"(fs_selector));

    printf("[KPCR] KPCR basariyla kuruldu. Base: %p, FS Selector: 0x%X\n", &kpcr, fs_selector);
}

} // namespace kernel
} // namespace xbe
