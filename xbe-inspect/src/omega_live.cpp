// Optional Kodi Windows VM front end. No guest files are rewritten.
#include "omega_live.hpp"
#include "kernel/xodk.hpp"
#include <chrono>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace xbe::live {
namespace {
using MakeKey = void (__attribute__((thiscall)) *)(void*, unsigned, unsigned);
MakeKey make_key;
int pad = -1;
uint32_t* screen;

// Read one edge per Kodi event pump. The host generates navigation repeats.
extern "C" bool __attribute__((thiscall,noinline)) omega_next_key(void*, float, void* key) {
    // Sample from the input pump outside renderer locks. Do not change the
    // last recorded guest kernel ordinal for a diagnostic observation.
    static const bool trace = std::getenv("XXCL_LIVE_MEMORY") != nullptr;
    if (trace) {
        using namespace std::chrono;
        static auto start = steady_clock::now();
        static const auto initial_tsc = __builtin_ia32_rdtsc();
        static auto next = start;
        const auto now = steady_clock::now();
        if (now >= next) {
            next = now + seconds(2);
            uint32_t stats[9]{};
            kernel::sample_memory(stats);
            dprintf(3, "TSC ms=%lld cycles=%llu\n",
                    static_cast<long long>(duration_cast<milliseconds>(now-start).count()),
                    static_cast<unsigned long long>(__builtin_ia32_rdtsc()-initial_tsc));
            dprintf(3, "MEM ms=%lld free=%u committed=%u reserved=%u pool_pages=%u image_pages=%u\n",
                    static_cast<long long>(duration_cast<milliseconds>(now-start).count()),
                    stats[2]*4096, stats[3], stats[4], stats[6], stats[8]);
        }
    }
    char input = 0;
    if (read(pad, &input, 1) != 1) return false;
    constexpr char codes[] = "abxykwudlrsp";
    constexpr unsigned ids[] = {256,257,258,259,260,261,270,271,272,273,274,275};
    for (unsigned i = 0; i < sizeof(codes)-1; ++i) {
        if (input != codes[i]) continue;
        make_key(key, ids[i], 0);
        dprintf(3, "PAD %c %u\n", input, ids[i]);
        return true;
    }
    return false;
}

// QEMU standard VGA at an explicit PCI slot in the disposable VM.
// Map only its PCI resources. The SDL dummy renderer remains available.
bool init_display() {
    const int pixels = open("/sys/bus/pci/devices/0000:00:02.0/resource0", O_RDWR|O_CLOEXEC);
    const int regs = open("/sys/bus/pci/devices/0000:00:02.0/resource2", O_RDWR|O_CLOEXEC);
    if (pixels < 0 || regs < 0) return false;
    auto* fb = mmap(nullptr, 720 * 480 * 4, PROT_READ|PROT_WRITE, MAP_SHARED, pixels, 0);
    auto* page = mmap(nullptr, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, regs, 0);
    close(regs);
    close(pixels);
    if (fb == MAP_FAILED || page == MAP_FAILED) return false;
    auto* vbe = reinterpret_cast<volatile uint16_t*>(static_cast<char*>(page) + 0x500);
    if ((vbe[0] & 0xfff0) != 0xb0c0) return false;
    vbe[4] = 0;
    vbe[1] = 720;
    vbe[2] = 480;
    vbe[3] = 32;
    vbe[4] = 0x41;
    vbe[6] = 720;
    vbe[8] = vbe[9] = 0;
    screen = static_cast<uint32_t*>(fb);
    munmap(page, 4096);
    return true;
}
} // namespace

bool bind_input(const ParseResult& image) {
    const char* binding = std::getenv("XXCL_OMEGA_LIVE");
    if (!binding) return true;
    uint32_t process, poll, ctor;
    if (std::sscanf(binding, "%x,%x,%x", &process, &poll, &ctor) != 3) return false;
    const auto contains = [&](uint32_t addr, unsigned length) {
        for (const auto& s : image.sections) {
            if (s.name == ".text" && addr >= s.virtual_address &&
                uint64_t(addr - s.virtual_address) + length <= std::min(s.virtual_size, s.raw_size)) return true;
        }
        return false;
    };
    if (!contains(process, 0x32) || !contains(poll, 1) || !contains(ctor, 1)) return false;
    // Bind the verified i386 CInputManager::Process call to a host provider
    // instead of emulating USB. Preserve CKey construction and OnKey dispatch.
    auto* call = reinterpret_cast<unsigned char*>(process + 0x2d);
    uint32_t delta;
    std::memcpy(&delta, call + 1, 4);
    if (*call != 0xE8 || process + 0x32 + delta != poll) return false;
    pad = open("/tmp/pad", O_RDWR|O_NONBLOCK|O_CLOEXEC);
    if (pad < 0 || !init_display()) {
        dprintf(3, "LIVE_ERROR input or VGA setup failed\n");
        return false;
    }
    make_key = reinterpret_cast<MakeKey>(ctor);
    delta = reinterpret_cast<uint32_t>(&omega_next_key) - (process + 0x32);
    std::memcpy(call + 1, &delta, 4);
    dprintf(3, "LIVE_READY 720x480\n");
    return true;
}

void present(const kernel::Nv2aFrame& frame) {
    if (!screen || frame.width != 720 || frame.height != 480 || frame.pixels.size() != 720*480) return;
    std::memcpy(screen, frame.pixels.data(), 720*480*4);
    static uint64_t last = 0;
    if (frame.flip <= 12 || last / 10 != frame.flip / 10)
        dprintf(3, "FRAME %llu %llu\n", (unsigned long long)frame.flip, (unsigned long long)frame.draws);
    last = frame.flip;
}
} // namespace xbe::live
