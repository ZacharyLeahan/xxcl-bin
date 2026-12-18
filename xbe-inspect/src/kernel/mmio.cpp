#include "mmio.hpp"
#include "apu.hpp"

#include <sys/mman.h>
#include <sys/syscall.h>
#include <cstdlib>
#include <unistd.h>

namespace xbe::kernel {

namespace {

constexpr uintptr_t pfifo_page = 0xFD002000;
constexpr uintptr_t pgraph_page = 0xFD400000;
constexpr uintptr_t crtc_page = 0xFD600000;
constexpr uintptr_t crtc_status = crtc_page + 0x100;
constexpr uintptr_t master_status = 0xFD000100;
constexpr uint32_t crtc_interrupt = 1u << 24;
constexpr uintptr_t controller_base = 0xFEC00000;
constexpr size_t controller_page_size = 0x1000;
constexpr uintptr_t apu_base = 0xFE800000;
constexpr size_t apu_region_size = 0x80000;
constexpr uintptr_t controller_ready = controller_base + 0x130;
constexpr uintptr_t command_ack_0 = controller_base + 0x11B;
constexpr uintptr_t command_ack_1 = controller_base + 0x17B;
constexpr uintptr_t page_mask = ~static_cast<uintptr_t>(0xFFF);
thread_local uint32_t prior_status = 0;
thread_local uintptr_t pending_write = 0;
thread_local uintptr_t pending_page = 0;
bool trace_apu_writes = false;

bool is_apu_address(uintptr_t address) {
    return address >= apu_base && address < apu_base + apu_region_size;
}

void trace_apu_write(uintptr_t address) {
    if (!trace_apu_writes) return;

    const uint32_t value = *reinterpret_cast<volatile uint32_t*>(address & ~uintptr_t{3});
    char line[48] = "[APU MMIO] write 0x";
    size_t position = sizeof("[APU MMIO] write 0x") - 1;
    auto append_hex = [&line, &position](uint32_t number) {
        for (int shift = 28; shift >= 0; shift -= 4) {
            const uint32_t digit = (number >> shift) & 0xf;
            line[position++] = static_cast<char>(digit < 10 ? '0' + digit : 'A' + digit - 10);
        }
    };
    append_hex(static_cast<uint32_t>(address));
    line[position++] = ' ';
    line[position++] = '=';
    line[position++] = ' ';
    line[position++] = '0';
    line[position++] = 'x';
    append_hex(value);
    line[position++] = '\n';
    if (write(STDERR_FILENO, line, position) < 0) return;
}

} // namespace

bool mmio_initialize_nv2a() {
    for (auto page : {pfifo_page, pgraph_page, crtc_page}) {
        if (mprotect(reinterpret_cast<void*>(page), controller_page_size, PROT_READ)) return false;
    }
    return true;
}

bool mmio_raise_frame_finished(uint32_t index) {
    auto* master = reinterpret_cast<volatile uint32_t*>(master_status);
    auto* graph = reinterpret_cast<volatile uint32_t*>(pgraph_page);
    if (!(master[16] & 1) || !(graph[0x140 / 4] & 0x100000) || graph[0x100 / 4]) return false;
    auto* page = reinterpret_cast<void*>(pgraph_page);
    if (mprotect(page, controller_page_size, PROT_READ | PROT_WRITE)) return false;
    graph[0x1A88 / 4] = index;
    graph[0x704 / 4] = 0x100; // trapped method
    graph[0x708 / 4] = 0xFAB;
    graph[0x108 / 4] = 2; // data error handled by the guest software method dispatcher
    graph[0x100 / 4] = 0x100000;
    *master = *master | 0x1000;
    return mprotect(page, controller_page_size, PROT_READ) == 0;
}

bool mmio_raise_vblank() {
    auto* master = reinterpret_cast<volatile uint32_t*>(master_status);
    auto* status = reinterpret_cast<volatile uint32_t*>(crtc_status);
    if (!(master[0x40 / 4] & 1) || !(status[0x40 / 4] & 1)) return false;
    // Guest writes to PCRTC_INTR_0 acknowledge a pending interrupt. Trap
    // those writes so the guest ISR sees the corresponding PMC bit drop.
    auto* page = reinterpret_cast<void*>(crtc_page);
    if (mprotect(page, controller_page_size, PROT_READ | PROT_WRITE)) return false;
    *status = 1;
    *master = *master | crtc_interrupt;
    return mprotect(page, controller_page_size, PROT_READ) == 0;
}

bool mmio_initialize_interrupt_controller() {
    *reinterpret_cast<volatile uint32_t*>(controller_ready) |= 0x100;
    return mprotect(reinterpret_cast<void*>(controller_base), controller_page_size, PROT_READ) == 0;
}

bool mmio_initialize_apu() {
    const char* trace_setting = std::getenv("XXCL_TRACE_APU");
    trace_apu_writes = trace_setting && trace_setting[0] == '1';
    return mprotect(reinterpret_cast<void*>(apu_base), apu_region_size, PROT_READ) == 0;
}

bool mmio_handle_write_fault(uintptr_t fault_address, ucontext_t* context) {
    const bool controller_write = fault_address >= controller_base &&
                                  fault_address < controller_base + controller_page_size;
    const uintptr_t page = fault_address & page_mask;
    const bool gpu_write = page == crtc_page || page == pfifo_page || page == pgraph_page;
    if ((!controller_write && !gpu_write && !is_apu_address(fault_address)) || pending_write != 0 ||
        (context->uc_mcontext.gregs[REG_ERR] & 0x2) == 0) {
        return false;
    }
    if (gpu_write) prior_status = *reinterpret_cast<volatile uint32_t*>(page + 0x100);
    if (syscall(SYS_mprotect, page, controller_page_size, PROT_READ | PROT_WRITE) != 0) {
        return false;
    }
    pending_write = fault_address;
    pending_page = page;
    context->uc_mcontext.gregs[REG_EFL] |= 0x100; // Single-step the original MMIO write.
    return true;
}

bool mmio_complete_write(ucontext_t* context) {
    if (pending_write == 0) return false;

    if (pending_write == pfifo_page + 0x100 || pending_write == pgraph_page + 0x100) {
        auto* status = reinterpret_cast<volatile uint32_t*>(pending_write);
        *status = prior_status & ~*status;
        if (pending_write == pgraph_page + 0x100 && !*status) {
            auto* master = reinterpret_cast<volatile uint32_t*>(master_status);
            *master = *master & ~0x1000u;
            *reinterpret_cast<volatile uint32_t*>(pgraph_page + 0x108) = 0;
        }
    } else if (pending_write == crtc_status) {
        auto* status = reinterpret_cast<volatile uint32_t*>(crtc_status);
        auto* master = reinterpret_cast<volatile uint32_t*>(master_status);
        if (*status & 1) *master = *master & ~crtc_interrupt;
        *status = (*master & crtc_interrupt) ? 1 : 0;
    } else if (pending_write == command_ack_0 || pending_write == command_ack_1) {
        *reinterpret_cast<volatile uint8_t*>(pending_write) &= static_cast<uint8_t>(~0x2);
    } else if (is_apu_address(pending_write)) {
        trace_apu_write(pending_write);
        const uint32_t value = *reinterpret_cast<volatile uint32_t*>(pending_write & ~uintptr_t{3});
        if (!apu_queue_mmio_write(pending_write, value)) return false;
    }
    if (syscall(SYS_mprotect, pending_page, controller_page_size, PROT_READ) != 0) return false;
    pending_write = 0;
    pending_page = 0;
    context->uc_mcontext.gregs[REG_EFL] &= ~0x100;
    return true;
}

} // namespace xbe::kernel
