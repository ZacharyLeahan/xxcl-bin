#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace xbe::kernel {

struct Nv2aVertex {
    float x, y, u, v;
};

struct Nv2aImage {
    std::span<uint32_t> pixels;
    uint32_t width, height, stride; // in pixels

    bool valid() const {
        return width && height && width <= 4096 && height <= 4096 && stride >= width &&
               uint64_t{height - 1} * stride + width <= pixels.size();
    }
};

// Screen-space, axis-aligned textured quad strip. Coordinates are in pixels
// and texels. This path does not execute arbitrary vertex or pixel shaders.
bool nv2a_blit(const Nv2aImage& source, Nv2aImage target,
               const std::array<Nv2aVertex, 4>& vertices, uint32_t mask, bool linear);

} // namespace xbe::kernel
