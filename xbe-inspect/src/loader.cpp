#include "kernel/handles.hpp"
#include "loader.hpp"
#include "omega_live.hpp"
#include "kernel.hpp"
#include "kernel/kpcr.hpp"
#include "kernel/vfs.hpp"
#include "kernel/mmio.hpp"
#include "kernel/apu.hpp"
#include <iostream>
#include <algorithm>
#include <fstream>
#include <sys/mman.h>
#include <unistd.h>
#include <cstring>
#include <cerrno>
#include <signal.h>
#include <sched.h>
#include <ucontext.h>
#include <cstdio>

namespace xbe {

static void print_str(const char* str) {
    size_t len = 0;
    while (str[len]) len++;
    if (write(STDERR_FILENO, str, len) < 0) return;
}

static void print_hex(uintptr_t val) {
    char buf[32];
    buf[0] = '0'; buf[1] = 'x';
    int pos = 2;
    for (int i = (sizeof(val) * 2) - 1; i >= 0; --i) {
        int nibble = (val >> (i * 4)) & 0xF;
        buf[pos++] = nibble < 10 ? '0' + nibble : 'A' + (nibble - 10);
    }
    buf[pos++] = '\n';
    if (write(STDERR_FILENO, buf, pos) < 0) return;
}

// Fatal path only. Let Linux validate each source range. A bad ESP/EBP
// must not cause a nested fault while reporting the original failure.
static void print_stack(uintptr_t sp, uintptr_t bp) {
    int fd[2];
    if (pipe(fd) != 0) return;
    auto sample = [&](uintptr_t address, uintptr_t* words, size_t count) {
        const auto bytes = static_cast<ssize_t>(count * sizeof(uintptr_t));
        return address >= sp && address - sp < 1024 * 1024 &&
               write(fd[1], reinterpret_cast<const void*>(address), bytes) == bytes &&
               read(fd[0], words, bytes) == bytes;
    };
    uintptr_t words[8];
    if (sample(sp, words, 8)) {
        for (auto value : words) {
            print_str("STACK="); print_hex(value);
        }
        for (int n = 0; n < 16 && !(bp & 3); ++n) {
            if (!sample(bp, words, 2) || !words[1]) break;
            print_str("EBP_RETURN="); print_hex(words[1]);
            if (words[0] <= bp) break;
            bp = words[0];
        }
    }
    close(fd[0]);
    close(fd[1]);
}

static void sigsegv_handler(int, siginfo_t* info, void* raw) {
    auto* context = static_cast<ucontext_t*>(raw);
    auto& regs = context->uc_mcontext.gregs;
    const auto address = reinterpret_cast<uintptr_t>(info->si_addr);
    if (kernel::mmio_handle_write_fault(address, context)) return;

    // Privileged x86 I/O and cache instructions raise #GP. Never reinterpret
    // a page fault as a port operation or read through a bogus guest PC.
    if (regs[REG_TRAPNO] == 13 && regs[REG_EIP]) {
        const auto* op = reinterpret_cast<const uint8_t*>(regs[REG_EIP]);
        switch (op[0]) {
        case 0xFA: // CLI
        case 0xFB: // STI
            // XODK uses CLI/POPFD around FIFO accesses. Native userspace
            // cannot change IF. Leave the host flags alone. This does not
            // provide single-CPU exclusion against another guest thread.
            ++regs[REG_EIP];
            return;
        case 0x0F:
            // XODK probes EBL_CR_POWERON before main. The retail CPU's
            // 5.5x bus multiplier is encoded as 4 in bits 22..27.
            if (op[1] == 0x32 && regs[REG_ECX] == 0x2a) {
                regs[REG_EAX] = 4u << 22;
                regs[REG_EDX] = 0;
                regs[REG_EIP] += 2;
                return;
            }
            if (op[1] == 0x08 || op[1] == 0x09) { // INVD, WBINVD
                regs[REG_EIP] += 2;
                return;
            }
            break;
        case 0xEC: // IN AL, DX
        case 0xE4: // IN AL, imm8
            regs[REG_EAX] &= 0xFFFFFF00;
            regs[REG_EIP] += op[0] == 0xEC ? 1 : 2;
            return;
        case 0xED: // IN EAX, DX
            regs[REG_EAX] = 0;
            ++regs[REG_EIP];
            return;
        case 0xEE: case 0xEF: case 0xE6: // OUT
            regs[REG_EIP] += op[0] == 0xE6 ? 2 : 1;
            return;
        }
    }

    // Only async-signal-safe output. No dereference of guest stack or code.
    print_str("[CRASH] SIGSEGV address=");
    print_hex(address);
    print_str("last recorded ordinal="); print_hex(last_kernel_call());
    print_str("EIP="); print_hex(regs[REG_EIP]);
    print_str("ESP="); print_hex(regs[REG_ESP]);
    print_str("EAX="); print_hex(regs[REG_EAX]);
    print_str("EBX="); print_hex(regs[REG_EBX]);
    print_str("ECX="); print_hex(regs[REG_ECX]);
    print_str("EDX="); print_hex(regs[REG_EDX]);
    print_str("ESI="); print_hex(regs[REG_ESI]);
    print_str("EDI="); print_hex(regs[REG_EDI]);
    print_str("EBP="); print_hex(regs[REG_EBP]);
    print_str("EFLAGS="); print_hex(regs[REG_EFL]);
    print_stack(regs[REG_ESP], regs[REG_EBP]);
    _exit(1);
}

static void sigtrap_handler(int, siginfo_t*, void* raw_context) {
    if (xbe::kernel::mmio_complete_write(reinterpret_cast<ucontext_t*>(raw_context))) return;
    _exit(1);
}

bool load_and_run(const ParseResult& res, const std::string& filepath) {
    if (!res.valid || !res.entry_point) {
        std::cerr << "[LOADER] No entry point in a file-backed section.\n";
        return false;
    }
    // Native code uses absolute pointers throughout. Refuse address collisions
    // instead of overwriting host memory or moving an unrelocated image.
    const auto base = res.base_address;
    const size_t size = res.image_size;
    auto* requested = reinterpret_cast<void*>(base);
    void* mem = mmap(requested, size, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (mem != requested || mem == MAP_FAILED) {
        if (mem != MAP_FAILED) munmap(mem, size);
        std::cerr << "[LOADER] XBE address range unavailable.\n";
        return false;
    }

    std::ifstream file(filepath, std::ios::binary);
    const auto read = [&](uint32_t address, uint32_t offset, uint32_t bytes) {
        if (!bytes) return true;
        file.seekg(offset);
        return static_cast<bool>(file.read(reinterpret_cast<char*>(address), bytes));
    };
    if (!read(base, 0, res.header_size)) return false;
    const auto page_mask = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE) - 1);
    for (const auto& section : res.sections) {
        // Files can pad the last sector. Only load bytes owned by this section.
        const uint32_t bytes = std::min(section.virtual_size, section.raw_size);
        if (!bytes) continue;
        const auto address = section.virtual_address;
        const auto first = address & ~page_mask;
        if (!read(address, section.raw_address, bytes) ||
            mprotect(reinterpret_cast<void*>(first), address - first + bytes,
                     PROT_READ | PROT_WRITE | PROT_EXEC)) {
            std::cerr << "[LOADER] Cannot load section " << section.name << "\n";
            return false;
        }
    }
    if (!resolve_kernel_imports(res)) {
        std::cerr << "[LOADER] Cannot map kernel imports.\n";
        return false;
    }

    if (!live::bind_input(res)) {
        std::cerr << "Unsupported Kodi input ABI or live display unavailable\n";
        return false;
    }
    struct sigaction sa{};
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sa.sa_sigaction = sigsegv_handler;
    if (sigaction(SIGSEGV, &sa, nullptr)) return false;
    sa.sa_sigaction = sigtrap_handler;
    if (sigaction(SIGTRAP, &sa, nullptr)) return false;
    if (!kernel::mmio_initialize_nv2a() || !kernel::mmio_initialize_apu()) return false;
    kernel::install_thread_suspend_handler(base, size);
    const uintptr_t ep_addr = res.entry_point;
    std::cout << "[LOADER] Entry Point (0x" << std::hex << ep_addr << std::dec << ") cagiriliyor...\n";
    
    xbe::kernel::init_xbox_kpcr();
    xbe::kernel::vfs_init();
    xbe::start_execution_timer();
    if (!xbe::kernel::apu_start_worker()) {
        std::cerr << "[APU] Could not start the APU device worker.\n";
        return false;
    }
    
    // The Xbox has one CPU. Descendant native guest threads inherit this
    // affinity, while the already running APU and NV2A workers stay free.
    const int cpu = sched_getcpu();
    cpu_set_t mask;
    CPU_ZERO(&mask);
    if (cpu >= 0 && cpu < CPU_SETSIZE) CPU_SET(cpu, &mask);
    if (cpu < 0 || cpu >= CPU_SETSIZE || sched_setaffinity(0, sizeof(mask), &mask)) {
        std::cerr << "[LOADER] Guest CPU affinity unavailable. Guest threads may run concurrently.\n";
    }

    typedef int (*XboxEntryPointFunc)();
    XboxEntryPointFunc ep_func = reinterpret_cast<XboxEntryPointFunc>(ep_addr);
    
    int ret_val = ep_func();
    
    std::cout << "\n\033[1;32m[BASARILI]\033[0m Entry Point calistirildi! Donus degeri (EAX): " << ret_val << "\n";
    
    return true;
}

} // namespace xbe
