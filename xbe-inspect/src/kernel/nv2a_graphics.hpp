#pragma once

#include "nv2a_pfifo.hpp"
#include "nv2a_blit.hpp"

#include <array>
#include <optional>
#include <vector>

namespace xbe::kernel {

class GuestDmaAccess;

// All views are borrowed for one submission. No guest pointers survive it.
struct Nv2aMemory {
    std::span<const uint32_t> ramin;
    std::span<uint32_t> mirror;
    const GuestDmaAccess* allocations = nullptr;
    uint32_t ramht = 0;
    uint8_t channel = 0;

    std::span<uint32_t> map(uint32_t address, size_t words) const;
    uint32_t instance(uint32_t handle, unsigned engine) const;
    std::span<uint32_t> dma_range(uint32_t handle, uint32_t offset, size_t words, bool write) const;
    std::span<uint32_t> writable(uint32_t handle, uint32_t offset, size_t words) const {
        return dma_range(handle, offset, words, true);
    }
};

struct Nv2aFrame {
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t flip = 0, draws = 0;
    std::vector<uint32_t> pixels; // tightly packed ARGB8888
};

enum class Nv2aResult { executed, jump, incomplete, invalid, unsupported, unmapped };

struct Nv2aSubmission {
    Nv2aResult result;
    uint32_t next_get;
    uint32_t header = 0;
};

// One DMA channel. Keep bindings and graphics state independent of SDL and
// of the host addresses used to back the guest's command and surface memory.
class Nv2aGraphics {
public:
    Nv2aSubmission step(const Nv2aMemory& memory, const Nv2aDmaObjectWords& dma,
                        uint32_t get, uint32_t put);
    Nv2aFrame take_frame();
    std::optional<uint32_t> take_finished_buffer() {
        auto value = finished_buffer_;
        finished_buffer_.reset();
        return value;
    }
    uint64_t color_clears() const { return color_clears_; }
    uint64_t depth_clears() const { return depth_clears_; }
    uint64_t draws() const { return draws_; }
    uint64_t flips() const { return flips_; }
    void vblank();
    uint64_t releases() const { return releases_; }

private:
    using Registers = std::array<uint32_t, 0x2000 / 4>;
    Nv2aResult execute(const Nv2aMemory& memory, const Nv2aMethodPacket& packet);
    Nv2aResult clear(const Nv2aMemory& memory, const Registers& state, uint32_t mask);
    std::array<uint8_t, 8> classes_{};
    Registers kelvin_{};
    std::array<std::array<uint32_t, 0x300 / 4>, 8> auxiliary_{};
    Nv2aResult draw(const Nv2aMemory& memory);
    // Retain guest coordinates only, never a mapped host pointer.
    struct Surface {
        uint32_t handle, offset, width, height, stride; // stride in 32-bit words
        bool rgb565;
    } pending_{};
    void color_written(const Registers& state);
    bool snapshot(const Nv2aMemory& memory);
    std::array<Nv2aVertex, 4> vertices_{};
    unsigned vertex_count_ = 0;
    uint32_t primitive_ = 0;
    bool traced_failure_ = false;
    std::vector<uint32_t> inline_words_;
    uint64_t draws_ = 0;
    uint64_t flips_ = 0;
    Nv2aFrame frame_;
    std::optional<uint32_t> finished_buffer_;
    uint64_t color_clears_ = 0;
    uint64_t depth_clears_ = 0;
    uint64_t releases_ = 0;
};

} // namespace xbe::kernel
