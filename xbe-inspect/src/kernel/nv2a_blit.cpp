#include "nv2a_blit.hpp"
#include "nv2a_texture.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace xbe::kernel {
bool nv2a_blit(const Nv2aImage& source, Nv2aImage target,
               const std::array<Nv2aVertex, 4>& vertices, uint32_t mask, bool linear) {
    const auto& [a, b, c, d] = vertices;
    if (!source.valid() || !target.valid() || a.x != c.x || b.x != d.x ||
        a.y != b.y || c.y != d.y || a.u != c.u || b.u != d.u ||
        a.v != b.v || c.v != d.v || !(a.x < b.x) || !(a.y < c.y)) return false;
    for (const auto& vertex : vertices) {
        for (float value : {vertex.x, vertex.y, vertex.u, vertex.v}) {
            if (!std::isfinite(value) || std::abs(value) > 65536) return false;
        }
    }
    const auto s = reinterpret_cast<uintptr_t>(source.pixels.data());
    const auto t = reinterpret_cast<uintptr_t>(target.pixels.data());
    if (s < uint64_t{t} + target.pixels.size_bytes() &&
        t < uint64_t{s} + source.pixels.size_bytes()) return false;

    // Integer destination sample centers. Interpolate before clipping so
    // partially visible rectangles use the corresponding part of the source.
    const auto bound = [](float n, uint32_t limit) {
        return static_cast<uint32_t>(std::clamp(std::ceil(n), 0.0f, float(limit)));
    };
    const auto left = bound(a.x, target.width), right = bound(b.x, target.width);
    const auto top = bound(a.y, target.height), bottom = bound(c.y, target.height);
    std::vector<Nv2aTap> columns(right - left);
    for (uint32_t x = left; x < right; ++x) {
        columns[x - left] = nv2a_tap(std::lerp(a.u, b.u, (x - a.x) / (b.x - a.x)), source.width, linear);
    }
    for (uint32_t y = top; y < bottom; ++y) {
        const Nv2aTap v = nv2a_tap(std::lerp(a.v, c.v, (y - a.y) / (c.y - a.y)), source.height, linear);
        auto* row = target.pixels.data() + y * target.stride;
        for (uint32_t x = left; x < right; ++x) {
            const uint32_t pixel = nv2a_sample(columns[x - left], v, [&](unsigned tx, unsigned ty) {
                return source.pixels[ty * source.stride + tx];
            });
            row[x] = (row[x] & ~mask) | (pixel & mask);
        }
    }
    return true;
}

} // namespace xbe::kernel
