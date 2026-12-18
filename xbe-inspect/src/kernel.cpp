#include "kernel.hpp"
#include "kernel/exports.hpp"
#include <iostream>
#include <atomic>
#include <cstdio>
#include <sys/mman.h>
#include <cstring>
#include <cerrno>
#include <chrono>
#include <cstdlib>

namespace xbe {

static std::chrono::time_point<std::chrono::high_resolution_clock> g_start_time;
static std::atomic<uint64_t> g_kernel_call_count{0};
static std::atomic<uint32_t> g_last_ordinal{0};

void start_execution_timer() {
    g_start_time = std::chrono::high_resolution_clock::now();
    g_kernel_call_count = 0;
    g_last_ordinal = 0;
}

uint32_t last_kernel_call() {
    static_assert(std::atomic<uint32_t>::is_always_lock_free);
    return g_last_ordinal.load(std::memory_order_relaxed);
}

void record_kernel_call(uint32_t ordinal) {
    static const bool trace = std::getenv("XXCL_TRACE_KERNEL") != nullptr;
    if (trace) {
        auto* name = kernel::get_kernel_export_name(ordinal);
        std::fprintf(stderr, "[XXCL] ordinal=%u %s\n", ordinal, name ? name : "Unknown");
    }
    g_kernel_call_count.fetch_add(1, std::memory_order_relaxed);
    g_last_ordinal.store(ordinal, std::memory_order_relaxed);
}

void print_execution_stats() {
    auto now = std::chrono::high_resolution_clock::now();
    auto duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_start_time).count();
    
    std::cout << "\n\033[1;36m[DEBUG INFO] --- YURUTME ISTATISTIKLERI ---\033[0m\n";
    std::cout << "Gecen Sure             : " << duration_ms << " ms\n";
    std::cout << "Yapilan Kernel Cagrisi : " << std::dec << g_kernel_call_count << " adet\n";
    std::cout << "Son Cagrilan Ordinal   : " << (g_last_ordinal ? std::to_string(g_last_ordinal) : "Yok") << "\n";
    std::cout << "\033[1;36m-------------------------------------------\033[0m\n";
}

[[noreturn]] void unresolved_stub(int ordinal) {
    record_kernel_call(ordinal);
    std::fprintf(stderr, "[UNIMPLEMENTED ORDINAL] %d (%s)\n", ordinal,
                 kernel::get_kernel_export_name(ordinal));
    print_execution_stats();
    // Other guest threads may still be using kernel services.
    std::_Exit(1);
}

bool resolve_kernel_imports(const ParseResult& res) {
    if (res.kernel_imports.empty()) return true;
    auto* table = reinterpret_cast<uint32_t*>(res.kernel_thunk_address);
    constexpr size_t stride = 16;
    if (res.kernel_imports.size() > SIZE_MAX / stride) return false;
    const size_t size = stride * res.kernel_imports.size();
    // The import table may contain more entries than fit on one page.
    auto* code = static_cast<uint8_t*>(mmap(nullptr, size, PROT_READ | PROT_WRITE,
                                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    if (code == MAP_FAILED) return false;
    size_t resolved = 0;
    for (size_t i = 0; i < res.kernel_imports.size(); ++i) {
        const uint32_t ordinal = res.kernel_imports[i];
        if (const auto handler = kernel::get_kernel_export(ordinal)) {
            table[i] = reinterpret_cast<uintptr_t>(handler);
            ++resolved;
            continue;
        }
        // push ordinal / mov eax, unresolved_stub / call eax / ud2
        auto* stub = code + i * stride;
        const uint32_t fn = reinterpret_cast<uintptr_t>(&unresolved_stub);
        stub[0] = 0x68;
        std::memcpy(stub + 1, &ordinal, sizeof(ordinal));
        stub[5] = 0xB8;
        std::memcpy(stub + 6, &fn, sizeof(fn));
        stub[10] = 0xFF;
        stub[11] = 0xD0;
        stub[12] = 0x0F;
        stub[13] = 0x0B;
        table[i] = reinterpret_cast<uintptr_t>(stub);
    }
    if (resolved == res.kernel_imports.size()) {
        munmap(code, size);
    } else if (mprotect(code, size, PROT_READ | PROT_EXEC)) {
        munmap(code, size);
        return false;
    }
    std::printf("[KERNEL] %zu of %zu kernel imports resolved.\n", resolved, res.kernel_imports.size());
    return true;
}

} // namespace xbe
