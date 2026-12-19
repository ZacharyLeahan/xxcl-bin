#include "nv2a_raster.hpp"
#include "nv2a_graphics.hpp"
#include "physical_memory.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace xbe::kernel {
namespace {

constexpr uint32_t kelvin = 0x97;
constexpr uint32_t dma_color = 0x194, dma_zeta = 0x198, dma_semaphore = 0x1A4;
constexpr uint32_t clip_x = 0x200, clip_y = 0x204, format = 0x208, pitch = 0x20C;
constexpr uint32_t color_offset = 0x210, zeta_offset = 0x214;
constexpr uint32_t semaphore_offset = 0x1D6C, semaphore_release = 0x1D70;
constexpr uint32_t zeta_value = 0x1D8C, color_value = 0x1D90, clear_surface = 0x1D94;
constexpr uint32_t rect_x = 0x1D98, rect_y = 0x1D9C;

// State setters can be stored before drawing is implemented. Keep commands
// with side effects (draw, report, flip, transfer, etc.) out of these ranges.
bool state_method(uint32_t method) {
    return (method >= 0x120 && method <= 0x128) || // flip indices
           (method >= 0x180 && method <= 0x1A8 && method != 0x18C) ||
           (method >= clip_x && method <= zeta_offset) ||
           (method >= 0x260 && method <= 0x27C) ||
           (method >= 0x288 && method <= 0x2A8) || method == 0x2B4 ||
           (method >= 0x2C0 && method <= 0x3FC) || // clipping and render state
           (method >= 0x420 && method <= 0x42C) || // texture matrix enables
           (method >= 0x1000 && method < 0x1400 && (method & 0x7F) <= 0x70) || // eight lights
           (method >= 0x43C && method <= 0x9FC) || // matrices and lighting
           (method >= 0xA10 && method <= 0xBFC) || // viewport and transform data
           method == 0x147C || method == 0x16BC ||
           (method >= 0x1720 && method <= 0x179C) ||
           (method >= 0x17BC && method <= 0x17C4) ||
           method == 0x17F8 || // NV097_SET_SHADER_CLIP_PLANE_MODE
           (method >= 0x1940 && method <= 0x197C) ||
           (method >= 0x1A10 && method <= 0x1AFC) || // constant vertex attributes 1..15
           (method >= 0x1B00 && method <= 0x1BFC) || // texture stages
           method == semaphore_offset ||
           (method >= 0x1D78 && method <= 0x1D84) ||
           method == zeta_value || method == color_value ||
           method == rect_x || method == rect_y ||
           method == 0x1E20 || method == 0x1E24 || // final combiner constants
           (method >= 0x1E40 && method <= 0x1E60) ||
           (method >= 0x1E68 && method <= 0x1E78) ||
           (method >= 0x1E94 && method <= 0x1EA4);
}

bool auxiliary_state(uint8_t object, uint32_t method) {
    switch (object) {
    case 0x39: return method >= 0x180 && method <= 0x188; // memory-to-memory
    case 0x62: return method >= 0x180 && method <= 0x188; // surfaces 2D
    case 0x9F: return (method >= 0x180 && method <= 0x19C) || method == 0x2FC; // blit
    default: return false;
    }
}

} // namespace

std::span<uint32_t> Nv2aMemory::map(uint32_t address, size_t words) const {
    if ((address & 3) || !words) return {};
    const size_t index = address / 4;
    if (index < mirror.size() && words <= mirror.size() - index) {
        return mirror.subspan(index, words);
    }
    return allocations ? allocations->words(address, words) : std::span<uint32_t>{};
}

uint32_t Nv2aMemory::instance(uint32_t handle, unsigned engine) const {
    const size_t start = ((ramht >> 4) & 31) * 1024;
    const size_t length = 1024u << ((ramht >> 16) & 3);
    if (start > ramin.size() || length > ramin.size() - start) return UINT32_MAX;
    // Search only the configured RAMHT. This also handles collision slots.
    for (size_t i = start; i < start + length; i += 2) {
        if (ramin[i] != handle) continue;
        const uint32_t context = ramin[i + 1];
        if (!(context & 0x80000000) || ((context >> 24) & 31) != channel ||
            ((context >> 16) & 3) != engine) continue;
        const uint32_t offset = (context & 0xFFFF) << 4;
        if (offset / 4 < ramin.size()) return offset;
    }
    return UINT32_MAX;
}

std::span<uint32_t> Nv2aMemory::dma_range(uint32_t handle, uint32_t offset, size_t words, bool write) const {
    const auto object = decode_nv2a_dma_object(ramin, instance(handle, 0));
    const uint32_t type = object.flags & 0xFFF;
    const uint64_t address = uint64_t{nv2a_dma_object_base_address(object)} + offset;
    if (object.status != Nv2aDmaObjectStatus::ok || (type != (write ? 3u : 2u) && type != 0x3D) ||
        (object.flags & 0x10000) || address > UINT32_MAX || offset > object.limit ||
        words > (uint64_t{object.limit} + 1 - offset) / 4) return {};
    // XODK uses target 2 (system RAM) for back-end fences. Restrict these
    // to the UMA mirror, never fall through to host allocation aliases.
    if ((object.flags & 0x20000) && address / 4 + words > mirror.size()) return {};
    return map(static_cast<uint32_t>(address), words);
}

Nv2aSubmission Nv2aGraphics::step(const Nv2aMemory& memory, const Nv2aDmaObjectWords& dma,
                                  uint32_t get, uint32_t put) {
    if (get == put) return {Nv2aResult::incomplete, get};
    const uint64_t address = uint64_t{nv2a_dma_object_base_address(dma)} + get;
    if (dma.status != Nv2aDmaObjectStatus::ok || ((get | put) & 3) ||
        address + 3 > dma.limit) return {Nv2aResult::invalid, get};
    const auto first = memory.map(address, 1);
    if (first.empty()) return {Nv2aResult::unmapped, get};
    const uint32_t header = first[0];
    if ((header & 3) || header == 0x20000) {
        const auto control = process_nv2a_dma_control_word(
            get, header, nv2a_dma_object_base_address(dma), dma.limit);
        if (control.status == Nv2aDmaControlStatus::jump) {
            return {Nv2aResult::jump, control.next_get, header};
        }
        return {Nv2aResult::unsupported, get, header};
    }

    const uint32_t count = 1 + ((header >> 18) & 0x7FF);
    const uint32_t bytes = count * 4;
    if (address + bytes - 1 > dma.limit || get > UINT32_MAX - bytes) {
        return {Nv2aResult::invalid, get, header};
    }
    if (get < put && bytes > put - get) return {Nv2aResult::incomplete, get, header};
    const auto words = memory.map(address, count);
    if (words.empty()) return {Nv2aResult::unmapped, get, header};
    // Snapshot before executing: a target may alias the pushbuffer.
    std::array<uint32_t, 2048> copy;
    std::copy(words.begin(), words.end(), copy.begin());
    const auto packet = decode_nv2a_method_packet({copy.data(), count});
    if (copy[0] != header || packet.status != Nv2aPacketStatus::ok) {
        return {Nv2aResult::invalid, get, header};
    }
    const auto result = execute(memory, packet);
    if (result != Nv2aResult::executed) return {result, get, header};
    // A single-buffered guest can submit a complete surface without flips.
    if (get + bytes == put && kelvin_[0x128 / 4] < 2) snapshot(memory);
    return {result, get + bytes, header};
}

Nv2aResult Nv2aGraphics::execute(const Nv2aMemory& memory, const Nv2aMethodPacket& packet) {
    if (packet.payload.empty()) return Nv2aResult::executed;
    const auto sub = packet.subchannel;
    if (packet.method == 0) {
        if (packet.method_count != 1) return Nv2aResult::unsupported;
        const uint32_t offset = memory.instance(packet.payload.front(), 1);
        if (offset == UINT32_MAX) return Nv2aResult::unmapped;
        const uint8_t object = memory.ramin[offset / 4] & 0xFF;
        if (object != kelvin && !auxiliary_state(object, 0x180)) return Nv2aResult::unsupported;
        classes_[sub] = object;
        return Nv2aResult::executed;
    }

    if (classes_[sub] == kelvin) {
        const auto value = packet.payload.front();
        if (packet.method == 0x100 && packet.method_count == 1 && value == 0xFAB) {
            // XODK queues the back buffer through a software method after FLIP.
            if (finished_buffer_) return Nv2aResult::incomplete;
            finished_buffer_ = kelvin_[0x1D8C / 4];
            return Nv2aResult::executed;
        }
        if (packet.method == 0x12C && packet.method_count == 1) { // FLIP_INCREMENT_WRITE
            const auto modulo = kelvin_[0x128 / 4];
            if (modulo < 2 || modulo > 7) return Nv2aResult::invalid;
            if (!snapshot(memory)) return Nv2aResult::unmapped;
            auto& write = kelvin_[0x124 / 4];
            write = (write + 1) % modulo;
            frame_.flip = ++flips_;
            return Nv2aResult::executed;
        }
        if (packet.method == 0x130 && packet.method_count == 1) { // FLIP_STALL
            return kelvin_[0x120 / 4] == kelvin_[0x124 / 4]
                ? Nv2aResult::incomplete : Nv2aResult::executed;
        }
        if (packet.method == 0x17FC && packet.method_count == 1) { // SET_BEGIN_END
            if ((value == 6 || value == 8 || value == 9) && !primitive_) {
                vertex_count_ = 0;
                inline_words_.clear();
                primitive_ = value;
                return Nv2aResult::executed;
            }
            if (value != 0 || !primitive_ || (primitive_ == 9 && vertex_count_ != 4)) return Nv2aResult::unsupported;
            const auto result = draw(memory);
            if (result == Nv2aResult::executed) primitive_ = 0;
            else if (!traced_failure_ && std::getenv("XXCL_TRACE_DRAW")) {
                traced_failure_ = true;
                std::printf("[DRAW] first failure after %llu draws\n", static_cast<unsigned long long>(draws_));
                std::printf("[DRAW] begin/end=%u primitive=%u words=%zu\n", value, primitive_, inline_words_.size());
                if (!value) {
                    for (unsigned method : {0x200,0x204,0x208,0x20c,0x210,0x304,0x30c,0x32c,0x344,0x348,
                            0x350,0x358,0x1b00,0x1b04,0x1b0c,0x1b10,0x1b14,0x1b1c,0x1e94,0x1e98}) {
                        std::printf("[DRAW] %04X=%08X\n", method, kelvin_[method/4]);
                    }
                    for (unsigned i = 0; i < 16; ++i)
                        std::printf("[DRAW] attr%u=%08X\n", i, kelvin_[0x1760/4+i]);
                    for (size_t i = 0; i < inline_words_.size() && i < 48; ++i)
                        std::printf("[DRAW] v%zu=%08X %g\n", i, inline_words_[i], std::bit_cast<float>(inline_words_[i]));
                }
            }
            return result;
        }
        if (packet.method == 0x1818 && !packet.incrementing && (primitive_ == 6 || primitive_ == 8)) {
            if (inline_words_.size() + packet.method_count > 65536) return Nv2aResult::invalid;
            inline_words_.insert(inline_words_.end(), packet.payload.begin(), packet.payload.end());
            return Nv2aResult::executed;
        }
        if ((packet.method == 0x18C8 || packet.method == 0x1590) &&
            packet.method_count == 2 && packet.incrementing) {
            kelvin_[0x1590 / 4] = value;
            kelvin_[0x1594 / 4] = packet.payload[1];
            return Nv2aResult::executed;
        }
        if (packet.method == 0x1518 && packet.method_count == 4 && packet.incrementing) {
            if (primitive_ != 9 || vertex_count_ >= vertices_.size() ||
                std::bit_cast<float>(packet.payload[3]) != 1.0f) return Nv2aResult::unsupported;
            vertices_[vertex_count_++] = {
                std::bit_cast<float>(value), std::bit_cast<float>(packet.payload[1]),
                std::bit_cast<float>(kelvin_[0x1590 / 4]), std::bit_cast<float>(kelvin_[0x1594 / 4])};
            return Nv2aResult::executed;
        }
    }

    // Validate the whole packet before changing state or guest memory. Permit
    // one terminal side effect, including a packed value + CLEAR_SURFACE.
    uint32_t method = packet.method;
    bool terminal = false;
    for (size_t i = 0; i < packet.payload.size(); ++i) {
        if (classes_[sub] == kelvin) {
            terminal = i + 1 == packet.payload.size() &&
                (method == clear_surface || method == semaphore_release);
            if (!terminal && !state_method(method) && method != 0x100 && method != 0x110 &&
                method != 0x1710 && method != 0x1714) { // No vertex cache to invalidate.
                return Nv2aResult::unsupported;
            }
        } else if (!auxiliary_state(classes_[sub], method)) {
            return Nv2aResult::unsupported;
        }
        if (packet.incrementing) method += 4;
    }

    method = packet.method;
    // Pure setters have already been validated. Only packed operations can
    // fail after applying register writes and need a transactional copy.
    Registers staged;
    const bool transactional = terminal && packet.payload.size() > 1;
    if (transactional) staged = kelvin_;
    auto& state = transactional ? staged : kelvin_;
    for (const auto value : packet.payload) {
        if (classes_[sub] != kelvin) {
            auxiliary_[sub][method / 4] = value;
        } else if (method == clear_surface) {
            const auto result = clear(memory, state, value);
            if (result != Nv2aResult::executed) return result;
        } else if (method == semaphore_release) {
            auto target = memory.writable(state[dma_semaphore / 4], state[semaphore_offset / 4], 1);
            if (target.empty()) return Nv2aResult::unmapped;
            std::atomic_ref<uint32_t>(target.front()).store(value, std::memory_order_release);
            ++releases_;
        } else {
            state[method / 4] = value;
        }
        if (packet.incrementing) method += 4;
    }
    if (transactional) kelvin_ = staged;
    return Nv2aResult::executed;
}

Nv2aResult Nv2aGraphics::clear(const Nv2aMemory& memory, const Registers& state, uint32_t mask) {
    const auto reg = [&](uint32_t method) { return state[method / 4]; };
    const uint32_t surface = reg(format);
    const bool color = mask & 0xF0, zeta = mask & 3;
    const uint32_t rgb = surface & 15;
    const bool rgb565 = rgb == 3, z16 = (surface & 0xF0) == 0x10;
    if ((mask & ~0xF3u) || (surface & 0xFF00) != 0x100 ||
        (color && !rgb565 && rgb != 4 && rgb != 5 && rgb != 8) ||
        (zeta && !z16 && (surface & 0xF0) != 0x20)) return Nv2aResult::unsupported;
    const uint32_t width = reg(clip_x) >> 16, height = reg(clip_y) >> 16;
    if (!width || !height || width > 4096 || height > 4096 ||
        (reg(clip_x) & 0xFFFF) || (reg(clip_y) & 0xFFFF)) return Nv2aResult::invalid;
    const uint32_t left = reg(rect_x) & 0xFFFF, top = reg(rect_y) & 0xFFFF;
    const uint32_t right = std::min(width, (reg(rect_x) >> 16) + 1);
    const uint32_t bottom = std::min(height, (reg(rect_y) >> 16) + 1);
    if (left >= right || top >= bottom) return Nv2aResult::executed;

    const auto target = [&](uint32_t handle, uint32_t offset, uint32_t stride, bool narrow) {
        const auto words = narrow ? (width + 1) / 2 : width;
        if (stride % 4 || stride / 4 < words) return std::span<uint32_t>{};
        return memory.writable(reg(handle), reg(offset), (height - 1) * (stride / 4) + words);
    };
    const uint32_t cp = reg(pitch) & 0xFFFF, zp = reg(pitch) >> 16;
    std::span<uint32_t> pixels, depth;
    if (color) pixels = target(dma_color, color_offset, cp, rgb565);
    if (zeta) depth = target(dma_zeta, zeta_offset, zp, z16);
    if ((color && pixels.empty()) || (zeta && depth.empty())) return Nv2aResult::unmapped;

    const auto fill = [&](std::span<uint32_t> data, uint32_t stride, uint32_t bits,
                          uint32_t value, bool narrow) {
        for (uint32_t y = top; y < bottom; ++y) {
            if (narrow) {
                // Only modify the requested half-word on odd clip and row boundaries.
                for (uint32_t x = left; x < right; ++x) {
                    auto& pair = data[y * (stride / 4) + x / 2];
                    const auto shift = 16 * (x % 2);
                    pair = (pair & ~(bits << shift)) | ((value & bits) << shift);
                }
                continue;
            }
            auto row = data.subspan(y * (stride / 4) + left, right - left);
            if (bits == UINT32_MAX) std::fill(row.begin(), row.end(), value);
            else for (auto& pixel : row) pixel = (pixel & ~bits) | (value & bits);
        }
    };
    if (zeta) {
        const uint32_t bits = z16 ? (mask & 1 ? 0xFFFF : 0)
                                  : (mask & 1 ? 0xFFFFFF00 : 0) | (mask & 2 ? 0xFF : 0);
        fill(depth, zp, bits, reg(zeta_value), z16);
        ++depth_clears_;
    }
    if (color) {
        const auto enabled = [mask](unsigned channel, uint32_t bits) { return mask & channel ? bits : 0; };
        const uint32_t bits = rgb565
            ? enabled(0x10, 0xF800) | enabled(0x20, 0x07E0) | enabled(0x40, 0x001F)
            : enabled(0x10, 0xFF0000) | enabled(0x20, 0xFF00) | enabled(0x40, 0xFF) | enabled(0x80, 0xFF000000);
        fill(pixels, cp, bits, reg(color_value), rgb565);
        ++color_clears_;
        color_written(state);
    }
    return Nv2aResult::executed;
}

void Nv2aGraphics::color_written(const Registers& state) {
    pending_ = {state[dma_color / 4], state[color_offset / 4],
                state[clip_x / 4] >> 16, state[clip_y / 4] >> 16,
                (state[pitch / 4] & 0xFFFF) / 4, (state[format / 4] & 15) == 3};
}

bool Nv2aGraphics::snapshot(const Nv2aMemory& memory) {
    const auto [handle, offset, width, height, stride, rgb565] = pending_;
    if (!width) return true;
    const auto words = rgb565 ? (width + 1) / 2 : width;
    auto source = memory.writable(handle, offset, (height - 1) * stride + words);
    if (source.empty()) return false;
    frame_.draws = draws_;
    frame_.width = width;
    frame_.height = height;
    frame_.pixels.resize(width * height);
    for (uint32_t y = 0; y < height; ++y) {
        const auto* row = source.data() + y * stride;
        auto* pixels = frame_.pixels.data() + y * width;
        if (rgb565) {
            for (uint32_t x = 0; x < width; ++x)
                pixels[x] = nv2a_rgb565(row[x / 2] >> (16 * (x % 2)));
        } else {
            std::copy_n(row, width, pixels);
        }
    }
    pending_ = {};
    return true;
}

void Nv2aGraphics::vblank() {
    const auto modulo = kelvin_[0x128 / 4];
    auto& read = kelvin_[0x120 / 4];
    if (modulo >= 2 && read == kelvin_[0x124 / 4]) read = (read + 1) % modulo;
}

Nv2aResult Nv2aGraphics::draw(const Nv2aMemory& memory) {
    const auto reg = [&](uint32_t method) { return kelvin_[method / 4]; };
    const uint32_t texture = reg(0x1B04), context = texture & 3;
    const uint32_t color = (texture >> 8) & 0xFF;
    const uint32_t rgb = reg(format) & 15;
    const bool textured = reg(0x1B0C) & (1u << 30);
    if ((textured && ((context != 1 && context != 2) || (texture & 0xF0) != 0x20)) ||
        (!textured && (primitive_ != 8 || ((reg(0x1B4C) | reg(0x1B8C) | reg(0x1BCC)) & (1u << 30)))) ||
        (reg(format) & 0xFF00) != 0x100 || (rgb != 4 && rgb != 5 && rgb != 8) ||
        reg(0x32C) ||
        (reg(clip_x) & 0xFFFF) || (reg(clip_y) & 0xFFFF)) return Nv2aResult::unsupported;

    const auto image = [&](uint32_t handle, uint32_t offset, uint32_t stride,
                           uint32_t w, uint32_t h, bool write) -> Nv2aImage {
        if (!w || !h || w > 4096 || h > 4096 || stride % 4 || stride / 4 < w) return {};
        const size_t words = (h - 1) * (stride / 4) + w;
        return {memory.dma_range(handle, offset, words, write), w, h, stride / 4};
    };
    const auto target = image(reg(dma_color), reg(color_offset), reg(pitch) & 0xFFFF,
                              reg(clip_x) >> 16, reg(clip_y) >> 16, true);
    if (target.pixels.empty()) return Nv2aResult::unmapped;
    const uint32_t mask = (reg(0x358) & 0x01010101) * 255;
    const uint32_t handle = reg(context == 1 ? 0x184 : 0x188);
    if (primitive_ == 6 || primitive_ == 8) {
        const Nv2aInlineLayout layout{primitive_ == 6, (reg(0x1770) & 0xFF) == 0x40};
        const bool rgba = (reg(0x176C) & 0xff) == 0x42 && (reg(0x1784) & 0xff) == 0x42;
        for (unsigned attribute = 0; attribute < 16; ++attribute) {
            const auto field = reg(0x1760 + 4 * attribute) & 0xFF;
            const uint32_t expected = attribute == 0 || (rgba && (attribute == 3 || attribute == 9)) ? 0x42 : attribute == 3 ? 0x40 :
                                      attribute == 4 && layout.specular ? 0x40 : attribute == 9 ? 0x22 : 0;
            if (expected ? field != expected : (field & 0xF0) != 0) return Nv2aResult::unsupported;
        }
        const bool blend = reg(0x304) && (reg(0x344) != 1 || reg(0x348) != 0);
        if ((blend && (reg(0x344) != 0x302 || reg(0x348) != 0x303)) ||
            (reg(0x304) && reg(0x350) != 0x8006)) return Nv2aResult::unsupported;
        Nv2aTexture source{static_cast<TextureFormat>(color), 1u << ((texture >> 20) & 15),
                           1u << ((texture >> 24) & 15), {}, ((reg(0x1B14) >> 16) & 0xFF) > 1};
        // With texture stages disabled, the diffuse color alone supplies
        // the fragment. Use the identity texel for the modulation path.
        static constexpr uint32_t white[] = {0xFFFFFFFF};
        if (!textured) {
            source = {TextureFormat::argb, 1, 1, white, false};
        } else if (source.pitched()) {
            const auto bytes = reg(0x1B10) >> 16;
            if (bytes % 4) return Nv2aResult::invalid;
            source.width = reg(0x1B1C) >> 16;
            source.height = reg(0x1B1C) & 0xFFFF;
            source.stride = bytes / 4;
        }
        if (!source.word_count()) return Nv2aResult::unsupported;
        if (textured) source.data = memory.dma_range(handle, reg(0x1B00), source.word_count(), false);
        if (source.data.empty()) return Nv2aResult::unmapped;
        Nv2aImage depth{};
        if (reg(0x30C)) {
            if ((reg(format) & 0xF0) != 0x20) return Nv2aResult::unsupported;
            depth = image(reg(dma_zeta), reg(zeta_offset), reg(pitch) >> 16, target.width, target.height, true);
            if (depth.pixels.empty()) return Nv2aResult::unmapped;
        }
        // Two unique-factor stages. First modulate texture 0 by diffuse.
        // Then sum spare0 * 1 and stage 1 constant 0 * 1 into spare0.
        // Ignore stale factor data when another combiner is selected.
        const bool add_constant = reg(0x1E60) == 0x11102 &&
            reg(0xAC0) == 0x08040000 && reg(0xAC4) == 0x0C200120 &&
            reg(0x1E40) == 0xC00 && reg(0x1E44) == 0xC00;
        const Nv2aRasterState state{target, depth, mask, reg(0x300) ? reg(0x33C) : 0x207,
                                    reg(0x340) & 255, reg(0x354), reg(0x35C) != 0, blend,
                                    add_constant ? reg(0xA64) & 0xFFFFFF : 0};
        std::vector<uint32_t> packed;
        if (rgba) {
            // XODK immediate mode emits XYZW, RGBA and STRQ as floats.
            if (layout.specular || inline_words_.size() % 12) return Nv2aResult::unsupported;
            packed.reserve(inline_words_.size() / 12 * 7);
            for (size_t i = 0; i < inline_words_.size(); i += 12) {
                const auto* v = inline_words_.data() + i;
                if (std::bit_cast<float>(v[11]) != 1.0f) return Nv2aResult::unsupported;
                uint32_t diffuse = 0;
                for (unsigned channel : {7u, 4u, 5u, 6u}) {
                    const float f = std::bit_cast<float>(v[channel]);
                    if (!std::isfinite(f)) return Nv2aResult::invalid;
                    diffuse = (diffuse << 8) | static_cast<uint32_t>(std::clamp(f, 0.f, 1.f)*255.f + .5f);
                }
                packed.insert(packed.end(), {v[0], v[1], v[2], v[3], diffuse, v[8], v[9]});
            }
        }
        if (!nv2a_draw_quads(state, rgba ? packed : inline_words_, layout, source)) return Nv2aResult::unsupported;
    } else {
        if (reg(0x304) || reg(0x30C) || (color != 0x12 && color != 0x1E)) return Nv2aResult::unsupported;
        const auto source = image(handle, reg(0x1B00), reg(0x1B10) >> 16,
                                  reg(0x1B1C) >> 16, reg(0x1B1C) & 0xFFFF, false);
        if (source.pixels.empty()) return Nv2aResult::unmapped;
        const bool linear = ((reg(0x1B14) >> 16) & 0xFF) > 1;
        if (!nv2a_blit(source, target, vertices_, mask, linear)) return Nv2aResult::unsupported;
    }
    color_written(kelvin_);
    ++draws_;
    return Nv2aResult::executed;
}

Nv2aFrame Nv2aGraphics::take_frame() {
    return std::exchange(frame_, {});
}

} // namespace xbe::kernel
