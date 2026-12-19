#include <atomic>
#include <sys/mman.h>
#include <cerrno>
#include "hal.hpp"
#include "nv2a.hpp"
#include "apu.hpp"
#include "mmio.hpp"
#include "../kernel.hpp"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <thread>

namespace xbe {
namespace kernel {


extern "C" uint32_t __attribute__((__stdcall__)) xbox_HalGetInterruptVector(
    uint32_t BusInterruptLevel,
    uint8_t* Irql
) {
    xbe::record_kernel_call(44);
    uint32_t vector = 0x30 + BusInterruptLevel;

    if (Irql) {
        *Irql = (uint8_t)(0x18);
    }

    printf("[KERNEL] HalGetInterruptVector -> IRQ: %u => Vector: 0x%02X, Irql: %u\n",
           BusInterruptLevel, vector, Irql ? *Irql : 0);

    return vector;
}


extern "C" void __attribute__((__stdcall__)) xbox_HalRegisterShutdownNotification(
    void* ShutdownRegistration,
    uint8_t Register
) {
    xbe::record_kernel_call(47);
    printf("[KERNEL] HalRegisterShutdownNotification -> RegPtr: %p, State: %u\n",
           ShutdownRegistration, Register);
}



// Bus 1 (NV2A GPU) için 256 baytlık PCI Configuration Space
static uint8_t g_nv2a_pci_config[256] = {0};
static bool g_pci_initialized = false;

static void init_nv2a_pci_space() {
    if (g_pci_initialized) return;
    memset(g_nv2a_pci_config, 0, sizeof(g_nv2a_pci_config));

    // 0x00: Vendor ID (0x10DE - NVIDIA) & Device ID (0x02A0 - NV2A)
    *(uint16_t*)&g_nv2a_pci_config[0x00] = 0x10DE;
    *(uint16_t*)&g_nv2a_pci_config[0x02] = 0x02A0;

    // 0x04: Command Register (Bus Master | Memory Space | I/O Space)
    *(uint16_t*)&g_nv2a_pci_config[0x04] = 0x0007;

    // 0x08: Revision ID (0xB2) & Class Code (0x030000 - VGA Compatible Controller)
    *(uint32_t*)&g_nv2a_pci_config[0x08] = 0x030000B2;

    // 0x10: BAR0 (MMIO Base: 0xFD000000)
    *(uint32_t*)&g_nv2a_pci_config[0x10] = 0xFD000000;

    // 0x40 - 0x44: AGP Capabilities & Status
    *(uint32_t*)&g_nv2a_pci_config[0x40] = 0x00200002;
    *(uint32_t*)&g_nv2a_pci_config[0x44] = 0x1F000217;

    // 0x4C: NV_PBUS_PCI_NV_4C
    *(uint32_t*)&g_nv2a_pci_config[0x4C] = 0x0000007F;

    // 0x50 - 0x54: AGP Command & Control
    *(uint32_t*)&g_nv2a_pci_config[0x50] = 0x00000100;

    g_pci_initialized = true;
    printf("[PCI] NV2A PCI Configuration Space basariyla ilklendirildi.\n");
}

// XODK reads RDTSC directly. In TCG its frequency can differ from the
// nominal Xbox processor frequency. Only adjust the advertised PLL for
// explicit live timing experiments, retaining the ordinary retail model.
static uint32_t live_pll() {
    constexpr uint32_t retail = (8u << 8) | 1u;
    using namespace std::chrono;
    const auto start = steady_clock::now();
    const auto before = __builtin_ia32_rdtsc();
    std::this_thread::sleep_for(milliseconds(100));
    const auto after = __builtin_ia32_rdtsc();
    const double elapsed = duration<double>(steady_clock::now() - start).count();
    if (elapsed <= 0 || after <= before) return retail;
    const double hz = (after - before) / elapsed;
    if (hz < 100000000 || hz > 10000000000.) return retail;
    constexpr double unit = 16666666.666 * 5.5;
    double error = hz;
    uint32_t best = retail;
    for (unsigned d = 1; d <= 255; ++d) {
        const unsigned m = static_cast<unsigned>(hz * d / unit + 0.5);
        if (!m || m > 255) continue;
        const double delta = unit * m / d - hz;
        const double distance = delta < 0 ? -delta : delta;
        if (distance < error) {
            error = distance;
            best = (m << 8) | d;
        }
    }
    dprintf(3, "CLOCK measured=%.0f advertised=%.0f pll=%u\n",
            hz, unit * (best >> 8) / (best & 255), best);
    return best;
}

extern "C" uint32_t __attribute__((__stdcall__)) xbox_HalReadWritePCISpace(
    uint32_t BusNumber,
    uint32_t SlotNumber,
    uint32_t RegisterNumber,
    void* Buffer,
    uint32_t Length,
    uint8_t WritePCISpace
) {
    xbe::record_kernel_call(46);
    if (!Buffer || Length == 0) return 0;
    // The northbridge PLL is not part of NV2A's PCI config. XODK derives
    // the 133.33 MHz front-side bus from a 16.67 MHz crystal times eight.
    if (BusNumber == 0 && SlotNumber == 0x60 && RegisterNumber == 0x6c &&
        Length == 4 && !WritePCISpace) {
        static const uint32_t pll = std::getenv("XXCL_OMEGA_LIVE") && std::getenv("XXCL_LIVE_PLL")
            ? live_pll() : (8u << 8) | 1u;
        std::memcpy(Buffer, &pll, sizeof(pll));
        return sizeof(pll);
    }
    init_nv2a_pci_space();

    if (RegisterNumber >= 256 || Length > 256 - RegisterNumber) {
        printf("[PCI] Uyari: Register sinir asimi (Reg: 0x%X, Len: %u)\n", RegisterNumber, Length);
        return 0;
    }

    if (WritePCISpace) {
        memcpy(&g_nv2a_pci_config[RegisterNumber], Buffer, Length);
        uint32_t val = 0;
        memcpy(&val, Buffer, (Length <= 4) ? Length : 4);
        printf("[PCI] WRITE -> Bus: %u, Slot: 0x%04X, Reg: 0x%02X, Len: %u, Val: 0x%08X\n",
               BusNumber, SlotNumber, RegisterNumber, Length, val);
    } else {
        memcpy(Buffer, &g_nv2a_pci_config[RegisterNumber], Length);
        uint32_t val = 0;
        memcpy(&val, Buffer, (Length <= 4) ? Length : 4);
        printf("[PCI] READ  -> Bus: %u, Slot: 0x%04X, Reg: 0x%02X, Len: %u => Val: 0x%08X\n",
               BusNumber, SlotNumber, RegisterNumber, Length, val);
    }

    return Length;
}


extern "C" void __attribute__((__stdcall__)) xbox_HalReturnToFirmware(uint32_t Routine) {
    xbe::record_kernel_call(49);
    printf("[KERNEL] HalReturnToFirmware(Routine: %u) cagrildi. Oyun kapaniyor/reboot ediliyor!\n", Routine);
    nv2a_stop_worker();
    apu_stop_worker();
    std::_Exit(0);
}

bool hal_init_mmio() {
    const auto map = [](uintptr_t base, size_t size) {
        auto* const requested = reinterpret_cast<void*>(base);
        void* mapped = mmap(requested, size, PROT_READ | PROT_WRITE,
                            MAP_SHARED | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (mapped == requested) return true;
        if (mapped != MAP_FAILED) munmap(mapped, size);
        std::fprintf(stderr, "[HAL] Cannot reserve MMIO at 0x%08X\n", base);
        return false;
    };
    return map(0xFED00000, 0x10000) && map(0xFEC00000, 0x10000) &&
           map(0xFE800000, 0x80000) && mmio_initialize_interrupt_controller() && apu_initialize();
}

} // namespace kernel
} // namespace xbe

static std::atomic<void*> saved_av_data{nullptr};

extern "C" void* __attribute__((stdcall)) xbox_AvGetSavedDataAddress() {
    return saved_av_data.load();
}

extern "C" void __attribute__((stdcall)) xbox_AvSetSavedDataAddress(void* address) {
    saved_av_data.store(address);
}

extern "C" uint32_t __attribute__((stdcall)) xbox_AvSetDisplayMode(
    void* registers, uint32_t step, uint32_t mode, uint32_t format, uint32_t pitch, uint32_t frame) {
    // One-step mode programming. PCRTC_START is a byte address in framebuffer memory.
    if (reinterpret_cast<uintptr_t>(registers) == 0xFD000000 && step == 0) {
        *reinterpret_cast<volatile uint32_t*>(0xFD600800) = frame & 0x07FFFFFC;
        std::printf("[AV] mode=%08X format=%X pitch=%u start=%08X\n", mode, format, pitch, frame);
    }
    return 0;
}

extern "C" uint32_t __attribute__((__stdcall__)) xbox_AvSendTVEncoderOption(
    void*,
    uint32_t OptionSize,
    uint32_t OptionType,
    void* result
) {
    xbe::record_kernel_call(2);
    if (OptionSize == 6 && result) {
        // AV_OPTION_GET_SETTINGS: NTSC-M, standard composite pack.
        const uint32_t settings = 0x101;
        std::memcpy(result, &settings, sizeof(settings));
    }
    printf("[KERNEL] AvSendTVEncoderOption cagrildi -> Type: %u, Size: %u\n", OptionType, OptionSize);
    return 0; // STATUS_SUCCESS
}
