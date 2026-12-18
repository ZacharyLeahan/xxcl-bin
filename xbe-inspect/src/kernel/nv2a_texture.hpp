#pragma once

#include <algorithm>
#include <cstdint>
#include <span>

namespace xbe::kernel {

enum class TextureFormat : uint8_t {
    argb = 0x06, xrgb = 0x07, dxt1 = 0x0C, dxt3 = 0x0E, dxt5 = 0x0F,
    linear_argb = 0x12, alpha8 = 0x19, linear_xrgb = 0x1E
};

struct Nv2aTexture {
    TextureFormat format;
    uint32_t width, height;
    std::span<const uint32_t> data;
    bool bilinear;
    uint32_t stride = 0; // in pixels, for linear images

    bool pitched() const {
        return format == TextureFormat::linear_argb || format == TextureFormat::linear_xrgb;
    }

    // Only the base mip level is sampled.
    size_t word_count() const;
    uint32_t texel(uint32_t x, uint32_t y) const;
};

uint32_t nv2a_rgb565(uint32_t value);
uint32_t nv2a_dxt1_texel(std::span<const uint32_t, 2> block, unsigned index);

struct Nv2aTap {
    uint32_t first, second, weight;
};

inline Nv2aTap nv2a_tap(float pos, uint32_t extent, bool linear) {
    const float clamped = std::clamp(pos - (linear ? 0.5f : 0.0f), 0.0f, float(extent - 1));
    const auto first = static_cast<uint32_t>(clamped);
    return {first, std::min(first + 1, extent - 1),
            linear ? static_cast<uint32_t>((clamped - first) * 256) : 0};
}

// Interpolate two non-adjacent channels at a time in 8.8 fixed point.
inline uint32_t nv2a_mix(uint32_t a, uint32_t b, uint32_t weight) {
    constexpr uint32_t lanes = 0x00FF00FF;
    const auto pair = [&](uint32_t x, uint32_t y) {
        return ((((x & lanes) * (256 - weight) + (y & lanes) * weight) + 0x00800080) >> 8) & lanes;
    };
    return pair(a, b) | (pair(a >> 8, b >> 8) << 8);
}

template<class Read>
uint32_t nv2a_sample(const Nv2aTap& u, const Nv2aTap& v, Read read) {
    const auto row = [&](uint32_t y) {
        const uint32_t p = read(u.first, y);
        return u.weight ? nv2a_mix(p, read(u.second, y), u.weight) : p;
    };
    const uint32_t first = row(v.first);
    return v.weight ? nv2a_mix(first, row(v.second), v.weight) : first;
}

template<class Operation>
uint32_t nv2a_channels(uint32_t a, uint32_t b, Operation op) {
    uint32_t result = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) {
        result |= op((a >> shift) & 255, (b >> shift) & 255) << shift;
    }
    return result;
}

} // namespace xbe::kernel
