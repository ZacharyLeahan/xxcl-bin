#include "nv2a_texture.hpp"

#include <bit>

namespace xbe::kernel {

uint32_t nv2a_rgb565(uint32_t value) {
    const uint32_t r = (value >> 11) & 31, g = (value >> 5) & 63, b = value & 31;
    return 0xFF000000 | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
}

namespace {

uint32_t spread(uint32_t x) {
    x = (x | (x << 8)) & 0x00FF00FF;
    x = (x | (x << 4)) & 0x0F0F0F0F;
    x = (x | (x << 2)) & 0x33333333;
    return (x | (x << 1)) & 0x55555555;
}

uint32_t dxt_color(std::span<const uint32_t, 2> block, unsigned index, bool dxt1) {
    const uint32_t first = block[0] & 0xFFFF, second = block[0] >> 16;
    const uint32_t code = (block[1] >> (2 * (index & 15))) & 3;
    if (code == 0) return nv2a_rgb565(first);
    if (code == 1) return nv2a_rgb565(second);
    if (dxt1 && first <= second && code == 3) return 0;
    return nv2a_channels(nv2a_rgb565(first), nv2a_rgb565(second), [=](unsigned a, unsigned b) {
        if (dxt1 && first <= second) return (a + b) / 2;
        return code == 2 ? (2 * a + b) / 3 : (a + 2 * b) / 3;
    });
}

uint32_t dxt5_alpha(std::span<const uint32_t, 2> block, unsigned index) {
    const uint32_t a = block[0] & 255, b = (block[0] >> 8) & 255;
    const uint64_t bits = (uint64_t{block[1]} << 16) | (block[0] >> 16);
    const unsigned code = (bits >> (3 * index)) & 7;
    if (code == 0) return a;
    if (code == 1) return b;
    if (a <= b && code >= 6) return code == 6 ? 0 : 255;
    const unsigned steps = a > b ? 7 : 5;
    return ((steps + 1 - code) * a + (code - 1) * b) / steps;
}

} // namespace

uint32_t nv2a_dxt1_texel(std::span<const uint32_t, 2> block, unsigned index) {
    return dxt_color(block, index, true);
}

size_t Nv2aTexture::word_count() const {
    if (!width || !height || width > 4096 || height > 4096) return 0;
    if (!pitched() && (!std::has_single_bit(width) || !std::has_single_bit(height))) return 0;
    switch (format) {
    case TextureFormat::alpha8: return (width * height + 3) / 4;
    case TextureFormat::linear_argb:
    case TextureFormat::linear_xrgb:
        return stride >= width && stride <= 0xFFFF / 4 ? (height - 1) * stride + width : 0;
    case TextureFormat::argb:
    case TextureFormat::xrgb: return width * height;
    case TextureFormat::dxt3:
    case TextureFormat::dxt5: return ((width + 3) / 4) * ((height + 3) / 4) * 4;
    case TextureFormat::dxt1: return ((width + 3) / 4) * ((height + 3) / 4) * 2;
    }
    return 0;
}

uint32_t Nv2aTexture::texel(uint32_t x, uint32_t y) const {
    if (x >= width || y >= height) return 0;
    if (pitched()) {
        const size_t offset = y * stride + x;
        if (offset >= data.size()) return 0;
        return data[offset] | (format == TextureFormat::linear_xrgb ? 0xFF000000 : 0);
    }
    if (format == TextureFormat::dxt1 || format == TextureFormat::dxt3 || format == TextureFormat::dxt5) {
        const unsigned words = format == TextureFormat::dxt1 ? 2 : 4;
        const size_t offset = (y / 4 * ((width + 3) / 4) + x / 4) * words;
        if (offset + words > data.size()) return 0;
        const auto block = data.subspan(offset, words);
        const unsigned index = y % 4 * 4 + x % 4;
        if (words == 2) return nv2a_dxt1_texel(block.first<2>(), index);
        // BC2/BC3 always have a four-color palette, even with reversed endpoints.
        const uint32_t alpha = format == TextureFormat::dxt3
            ? ((block[index / 8] >> (4 * (index % 8))) & 15) * 17
            : dxt5_alpha(block.first<2>(), index);
        return (alpha << 24) | (dxt_color(block.last<2>(), index, false) & 0xFFFFFF);
    }
    // Rectangular swizzles interleave only the bits common to X and Y.
    const uint32_t side = std::min(width, height);
    const uint32_t mask = side - 1;
    const uint32_t offset = ((x | y) & ~mask) * side + spread(x & mask) + 2 * spread(y & mask);
    if (format == TextureFormat::alpha8) {
        if (offset / 4 >= data.size()) return 0;
        const uint32_t alpha = (data[offset / 4] >> (8 * (offset % 4))) & 255;
        return (alpha << 24) | 0xFFFFFF;
    }
    if (offset >= data.size()) return 0;
    return data[offset] | (format == TextureFormat::xrgb ? 0xFF000000 : 0);
}

} // namespace xbe::kernel
