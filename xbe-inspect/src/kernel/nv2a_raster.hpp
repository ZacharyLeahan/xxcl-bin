#pragma once

#include "nv2a_blit.hpp"
#include "nv2a_texture.hpp"

namespace xbe::kernel {

struct Nv2aRasterState {
    Nv2aImage color, depth;
    uint32_t write_mask;
    uint32_t alpha_function, alpha_reference;
    uint32_t depth_function;
    bool depth_write, blend;
    uint32_t add_rgb = 0;
};

// Pretransformed XYZW, packed diffuse, optional specular, normalized UV.
// A four-vertex triangle strip or a sequence of independent quads.
struct Nv2aInlineLayout {
    bool strip;
    bool specular;
};

bool nv2a_draw_quads(const Nv2aRasterState& state, std::span<const uint32_t> words,
                     Nv2aInlineLayout layout, const Nv2aTexture& texture);

} // namespace xbe::kernel
