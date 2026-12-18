#include "nv2a.hpp"
#include "mmio.hpp"
#include "nv2a_graphics.hpp"
#include "physical_memory.hpp"

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>

namespace xbe {
namespace kernel {

static pthread_t g_nv2a_worker_th;
static std::atomic<bool> g_nv2a_running{false};
static std::atomic<uint64_t> g_nv2a_pending_updates{0};
static std::atomic<uint32_t> g_nv2a_last_pending_get{0};
static std::atomic<uint32_t> g_nv2a_last_pending_put{0};

static std::atomic<bool> vblank_pending{false};
static std::atomic<uint32_t> finished_buffer{UINT32_MAX};

bool nv2a_raise_finished_buffer() {
    const uint32_t index = finished_buffer.load();
    if (index == UINT32_MAX || !mmio_raise_frame_finished(index)) return false;
    finished_buffer.store(UINT32_MAX);
    return true;
}
static std::atomic<uint64_t> draw_count{0}, flip_count{0};

static const char* stop_reason(Nv2aResult result) {
    switch (result) {
    case Nv2aResult::incomplete: return "waiting";
    case Nv2aResult::invalid: return "invalid";
    case Nv2aResult::unsupported: return "unsupported";
    case Nv2aResult::unmapped: return "unmapped";
    default: return "unknown";
    }
}

void nv2a_vblank() {
    vblank_pending = true;
}

static std::mutex frame_mutex;
static Nv2aFrame latest_frame;

Nv2aFrame nv2a_take_frame() {
    std::lock_guard lock(frame_mutex);
    return std::exchange(latest_frame, {});
}

static void* nv2a_worker_loop(void*) {
    const char* setting = std::getenv("XXCL_TRACE_GPU");
    const bool trace = setting && setting[0] == '1';
    volatile uint32_t* ptimer_time_0 = (volatile uint32_t*)0xFD009400; // PTIMER TIME_0
    Nv2aFifoObserver fifo_observer;
    Nv2aPfifoState pfifo_state;
    std::array<std::unique_ptr<Nv2aGraphics>, 16> channels;
    auto* ramht = reinterpret_cast<volatile uint32_t*>(0xFD002210);
    auto* fifo_dma_put = reinterpret_cast<volatile uint32_t*>(nv2a_fifo_dma_put_address);
    auto* fifo_dma_get = reinterpret_cast<volatile uint32_t*>(nv2a_fifo_dma_get_address);
    auto* fifo_mode = reinterpret_cast<volatile uint32_t*>(nv2a_fifo_mode_address);
    auto* fifo_push1 = reinterpret_cast<volatile uint32_t*>(nv2a_fifo_push1_address);
    auto* fifo_dma_instance = reinterpret_cast<volatile uint32_t*>(nv2a_fifo_dma_instance_address);
    auto* ramin = reinterpret_cast<const uint32_t*>(nv2a_ramin_base_address);
    uint32_t last_reported_dma_instance = UINT32_MAX;
    uint32_t last_reported_dma_get = UINT32_MAX;
    auto* pfb_write_buffer_cache = reinterpret_cast<volatile uint32_t*>(nv2a_pfb_write_buffer_cache_address);

    while (g_nv2a_running.load()) {
        if (vblank_pending.exchange(false)) {
            for (auto& channel : channels) if (channel) channel->vblank();
        }
        nv2a_complete_pfb_write_buffer_flush(pfb_write_buffer_cache);

        const uint32_t dma_instance = (*fifo_dma_instance & 0xffff) << 4;
        const auto dma_object = decode_nv2a_dma_object(
            std::span<const uint32_t>(ramin, nv2a_ramin_size / sizeof(uint32_t)),
            dma_instance);
        if (dma_object.status == Nv2aDmaObjectStatus::ok &&
            dma_instance != last_reported_dma_instance) {
            printf("[NV2A] DMA object RAMIN+0x%05X: flags=%08X limit=%08X frame=%08X\n",
                   dma_instance, dma_object.flags, dma_object.limit, dma_object.frame);
            last_reported_dma_instance = dma_instance;
        }

        // PTIMER ilerletmesi mevcut saat davranışını korur.
        *ptimer_time_0 = *ptimer_time_0 + 1000;

        const uint32_t active_channel = *fifo_push1 & 0xf;
        auto* user_dma_base = reinterpret_cast<volatile uint32_t*>(
            nv2a_user_base_address + active_channel * 0x10000);
        const bool enabled = pfifo_state.sync_active_dma_registers(
            *fifo_mode, *fifo_push1,
            user_dma_base + nv2a_user_dma_get_offset / sizeof(uint32_t),
            user_dma_base + nv2a_user_dma_put_offset / sizeof(uint32_t),
            fifo_dma_get, fifo_dma_put);

        if (enabled && dma_object.status == Nv2aDmaObjectStatus::ok &&
            *fifo_dma_get != *fifo_dma_put) {
            auto& graphics = channels[active_channel];
            if (!graphics) graphics = std::make_unique<Nv2aGraphics>();
            const uint32_t put = *fifo_dma_put;
            const auto color = graphics->color_clears();
            const auto depth = graphics->depth_clears();
            const auto releases = graphics->releases();
            const auto draws = graphics->draws();
            const auto flips = graphics->flips();
            for (unsigned budget = 0; budget < 512 && *fifo_dma_get != put; ++budget) {
                const uint32_t get = *fifo_dma_get;
                Nv2aSubmission submission;
                {
                    GuestDmaAccess access;
                    const Nv2aMemory memory{
                        {ramin, nv2a_ramin_size / 4},
                        {reinterpret_cast<uint32_t*>(0x80000000u), 0x04000000 / 4},
                        &access, *ramht, static_cast<uint8_t>(active_channel)};
                    submission = graphics->step(memory, dma_object, get, put);
                    // Inspect queued method headers without executing past a fault.
                    if (submission.result == Nv2aResult::unsupported &&
                        get != last_reported_dma_get && get < put && !(get & 3)) {
                        uint64_t cursor = get;
                        const uint64_t base = nv2a_dma_object_base_address(dma_object);
                        for (unsigned i = 0; i < 20 && cursor + 4 <= put; ++i) {
                            if (base + cursor + 3 > dma_object.limit) break;
                            const auto word = memory.map(base + cursor, 1);
                            if (word.empty()) break;
                            const uint32_t header = word[0];
                            const uint32_t count = (header >> 18) & 0x7ff;
                            if ((header & 3) || header == 0x20000 || !count) break;
                            printf("[NV2A] queued GET=%08X method=%04X count=%u channel=%u\n",
                                   static_cast<uint32_t>(cursor), header & 0x1ffc, count,
                                   (header >> 13) & 7);
                            cursor += 4 * (1 + count);
                        }
                    }
                }
                if (submission.result != Nv2aResult::executed &&
                    submission.result != Nv2aResult::jump) {
                    if (get != last_reported_dma_get && (trace || submission.result != Nv2aResult::incomplete)) {
                        printf("[NV2A] blocked GET=%08X PUT=%08X header=%08X reason=%s\n",
                               get, put, submission.header, stop_reason(submission.result));
                        if (std::getenv("XXCL_OMEGA_LIVE"))
                            dprintf(3, "GPU blocked GET=%08X PUT=%08X header=%08X reason=%s\n",
                                    get, put, submission.header, stop_reason(submission.result));
                        last_reported_dma_get = get;
                    }
                    break;
                }
                last_reported_dma_get = UINT32_MAX;
                *fifo_dma_get = submission.next_get;
                if (auto index = graphics->take_finished_buffer()) {
                    finished_buffer.store(*index);
                    break;
                }
                if (submission.result == Nv2aResult::jump) {
                    if (trace || !get) printf("[NV2A] DMA JUMP 0x%08X -> 0x%08X\n", get, submission.next_get);
                    break;
                }
            }
            pfifo_state.sync_active_dma_registers(
                *fifo_mode, *fifo_push1,
                user_dma_base + nv2a_user_dma_get_offset / sizeof(uint32_t),
                user_dma_base + nv2a_user_dma_put_offset / sizeof(uint32_t),
                fifo_dma_get, fifo_dma_put);
            if (auto frame = graphics->take_frame(); !frame.pixels.empty()) {
                std::lock_guard lock(frame_mutex);
                latest_frame = std::move(frame);
            }
            draw_count.fetch_add(graphics->draws() - draws, std::memory_order_relaxed);
            flip_count.fetch_add(graphics->flips() - flips, std::memory_order_relaxed);
            const bool milestone = (!color && graphics->color_clears()) ||
                (!draws && graphics->draws()) || (!flips && graphics->flips()) ||
                flips / 120 != graphics->flips() / 120;
            if (milestone || (trace && (graphics->color_clears() != color ||
                graphics->depth_clears() != depth || graphics->releases() != releases ||
                graphics->draws() != draws || graphics->flips() != flips))) {
                printf("[NV2A] GET=%08X color=%llu depth=%llu releases=%llu draws=%llu flips=%llu\n",
                       *fifo_dma_get, static_cast<unsigned long long>(graphics->color_clears()),
                       static_cast<unsigned long long>(graphics->depth_clears()),
                       static_cast<unsigned long long>(graphics->releases()),
                       static_cast<unsigned long long>(graphics->draws()),
                       static_cast<unsigned long long>(graphics->flips()));
            }
        }

        // USER DMA işaretçilerini seçili kanalın PFIFO durumuyla eşleştir.
        auto* status = reinterpret_cast<volatile uint32_t*>(nv2a_fifo_status_address);
        *status = (*status & ~0x10u) | (*fifo_dma_get == *fifo_dma_put ? 0x10u : 0);
        if (fifo_observer.observe(*fifo_dma_get, *fifo_dma_put)) {
            g_nv2a_last_pending_get.store(fifo_observer.get(), std::memory_order_relaxed);
            g_nv2a_last_pending_put.store(fifo_observer.put(), std::memory_order_relaxed);
            g_nv2a_pending_updates.store(fifo_observer.pending_updates(), std::memory_order_relaxed);
        }

        usleep(500);
    }
    return nullptr;
}

bool nv2a_start_worker() {
    if (g_nv2a_running.load()) return true;
    draw_count = 0;
    flip_count = 0;
    finished_buffer = UINT32_MAX;
    vblank_pending = false;
    g_nv2a_pending_updates.store(0, std::memory_order_relaxed);
    g_nv2a_last_pending_get.store(0, std::memory_order_relaxed);
    g_nv2a_last_pending_put.store(0, std::memory_order_relaxed);
    g_nv2a_running.store(true);

    if (pthread_create(&g_nv2a_worker_th, nullptr, nv2a_worker_loop, nullptr)) {
        g_nv2a_running = false;
        return false;
    }
    printf("[NV2A] Asenkron GPU Worker Thread (FIFO Puller / PTIMER) baslatildi.\n");
    return true;
}

void nv2a_stop_worker() {
    if (!g_nv2a_running.load()) return;
    g_nv2a_running.store(false);
    pthread_join(g_nv2a_worker_th, nullptr);
}

Nv2aDebugStats nv2a_debug_stats() {
    Nv2aDebugStats stats;
    stats.worker_running = g_nv2a_running.load();
    stats.draws = draw_count.load(std::memory_order_relaxed);
    stats.flips = flip_count.load(std::memory_order_relaxed);
    stats.pending_updates = g_nv2a_pending_updates.load(std::memory_order_relaxed);
    stats.last_pending_get = g_nv2a_last_pending_get.load(std::memory_order_relaxed);
    stats.last_pending_put = g_nv2a_last_pending_put.load(std::memory_order_relaxed);

    auto* fifo_dma_get = reinterpret_cast<volatile uint32_t*>(nv2a_fifo_dma_get_address);
    auto* fifo_dma_put = reinterpret_cast<volatile uint32_t*>(nv2a_fifo_dma_put_address);
    auto* fifo_status = reinterpret_cast<volatile uint32_t*>(nv2a_fifo_status_address);
    stats.fifo_get = *fifo_dma_get;
    stats.fifo_put = *fifo_dma_put;
    stats.fifo_status = *fifo_status;
    return stats;
}

bool nv2a_init_mmio() {
    // 0xFD000000 - 16MB mapped memory
    void* mmio = mmap((void*)0xFD000000, 0x01000000, PROT_READ | PROT_WRITE, 
                      MAP_SHARED | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (mmio != reinterpret_cast<void*>(0xFD000000u)) {
        printf("[NV2A] MMIO 0xFD000000 mmap BASARISIZ! (Hata: %s)\n", strerror(errno));
        return false;
    } else {
        // No runout entries are queued by the synchronous puller.
        *reinterpret_cast<volatile uint32_t*>(0xFD002400) = 1u << 4;
        // Boot firmware normally programs a 233 MHz core and four memory
        // partitions. XODK reads both before setting PTIMER and the FIFO.
        *reinterpret_cast<volatile uint32_t*>(0xFD680500) = (14u << 8) | 1u;
        *reinterpret_cast<volatile uint32_t*>(0xFD100200) = 3u;
        printf("[NV2A] NV2A MMIO sahte donanim alani (0xFD000000 - 16MB) basariyla eslendi.\n");
        return true;
    }
}

} // namespace kernel
} // namespace xbe
