#include "../src/kernel/mmio.hpp"

#include <cstdint>
#include <csignal>
#include <cstdlib>
#include <sys/mman.h>
#include <unistd.h>
#include <ucontext.h>

static void fault_handler(int, siginfo_t* info, void* raw_context) {
    auto* context = static_cast<ucontext_t*>(raw_context);
    if (!xbe::kernel::mmio_handle_write_fault(reinterpret_cast<uintptr_t>(info->si_addr), context)) _exit(2);
}

static void trap_handler(int, siginfo_t*, void* raw_context) {
    if (!xbe::kernel::mmio_complete_write(static_cast<ucontext_t*>(raw_context))) _exit(3);
}

int main() {
    constexpr uintptr_t base = 0xFEC00000;
    constexpr uintptr_t apu_base = 0xFE800000;
    void* page = mmap(reinterpret_cast<void*>(base), 0x1000, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (page == MAP_FAILED) return 1;
    void* apu = mmap(reinterpret_cast<void*>(apu_base), 0x80000, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (apu == MAP_FAILED) return 1;

    struct sigaction action{};
    action.sa_flags = SA_SIGINFO;
    sigemptyset(&action.sa_mask);
    action.sa_sigaction = fault_handler;
    if (sigaction(SIGSEGV, &action, nullptr) != 0) return 1;
    action.sa_sigaction = trap_handler;
    if (sigaction(SIGTRAP, &action, nullptr) != 0) return 1;

    if (setenv("XXCL_TRACE_APU", "1", 1) != 0) return 1;
    if (!xbe::kernel::mmio_initialize_interrupt_controller()) return 1;
    if (!xbe::kernel::mmio_initialize_apu()) return 1;
    auto* status = reinterpret_cast<volatile uint32_t*>(base + 0x130);
    if ((*status & 0x100) == 0) return 1;

    auto* command0 = reinterpret_cast<volatile uint8_t*>(base + 0x11B);
    auto* command1 = reinterpret_cast<volatile uint8_t*>(base + 0x17B);
    *command0 = 2;
    if ((*command0 & 2) != 0) return 1;
    *command1 = 2;
    if ((*command1 & 2) != 0) return 1;

    auto* ordinary_register = reinterpret_cast<volatile uint32_t*>(base + 0x12C);
    *ordinary_register = 0x1234;
    if (*ordinary_register != 0x1234) return 1;

    auto* apu_register = reinterpret_cast<volatile uint32_t*>(apu_base + 0x1100);
    *apu_register = 0x10203040;
    if (*apu_register != 0x10203040) return 1;
    auto* gpu = mmap(reinterpret_cast<void*>(0xFD000000), 0x601000, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (gpu != reinterpret_cast<void*>(0xFD000000)) return 4;
    auto* master = reinterpret_cast<volatile uint32_t*>(0xFD000100);
    auto* crtc = reinterpret_cast<volatile uint32_t*>(0xFD600100);
    auto* pfifo = reinterpret_cast<volatile uint32_t*>(0xFD002100);
    auto* pgraph = reinterpret_cast<volatile uint32_t*>(0xFD400100);
    *pfifo = 0xA5;
    *pgraph = 0x55;
    *master = 0x10;
    if (!xbe::kernel::mmio_initialize_nv2a()) return 5;
    *pfifo = 0x21;
    *pgraph = 0x11;
    if (*pfifo != 0x84 || *pgraph != 0x44 || xbe::kernel::mmio_raise_vblank()) return 6;
    master[16] = 1;
    if (xbe::kernel::mmio_raise_vblank()) return 7;
    crtc[16] = 1;
    if (!xbe::kernel::mmio_raise_vblank() || *master != 0x01000010 || *crtc != 1) return 8;
    *crtc = 0;
    if (*master != 0x01000010 || *crtc != 1) return 9;
    *crtc = 1;
    if (*master != 0x10 || *crtc != 0) return 10;
    *pgraph = 0x44;
    if (xbe::kernel::mmio_raise_frame_finished(1)) return 11;
    pgraph[16] = 0x100000;
    if (!xbe::kernel::mmio_raise_frame_finished(1) || *master != 0x1010 ||
        *pgraph != 0x100000 || pgraph[0x608 / 4] != 0xFAB ||
        pgraph[0x1988 / 4] != 1) return 12;
    if (xbe::kernel::mmio_raise_frame_finished(2)) return 13;
    *pgraph = 0x100000;
    if (*master != 0x10 || *pgraph || pgraph[2]) return 14;
    return 0;
}
