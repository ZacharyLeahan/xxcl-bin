#include "nv2a_raster.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <vector>

namespace xbe::kernel {
namespace {

bool compare(uint32_t function, uint32_t a, uint32_t b) {
    switch (function) {
    case 0x200: return false;
    case 0x201: return a < b;
    case 0x202: return a == b;
    case 0x203: return a <= b;
    case 0x204: return a > b;
    case 0x205: return a != b;
    case 0x206: return a >= b;
    case 0x207: return true;
    default: return false;
    }
}

struct Vertex {
    float x, y, z, w;
    uint32_t color;
    float u, v;
};

Vertex read_vertex(const uint32_t* data, bool specular) {
    return {std::bit_cast<float>(data[0]), std::bit_cast<float>(data[1]),
            std::bit_cast<float>(data[2]), std::bit_cast<float>(data[3]), data[4],
            std::bit_cast<float>(data[5 + specular]), std::bit_cast<float>(data[6 + specular])};
}

void fragment(const Nv2aRasterState& state, unsigned x, unsigned y, uint32_t z, uint32_t source) {
    const uint32_t alpha = source >> 24;
    if (!compare(state.alpha_function, alpha, state.alpha_reference)) return;
    if (!state.depth.pixels.empty()) {
        auto& depth = state.depth.pixels[y * state.depth.stride + x];
        if (!compare(state.depth_function, z, depth >> 8)) return;
        if (state.depth_write) depth = (z << 8) | (depth & 255);
    }
    if (state.blend && !alpha) return;
    auto& dest = state.color.pixels[y * state.color.stride + x];
    if (state.add_rgb) {
        source = nv2a_channels(source, state.add_rgb, [](unsigned a, unsigned b) {
            return std::min(255u, a+b);
        });
    }
    if (state.blend && alpha != 255) {
        source = nv2a_channels(source, dest, [alpha](unsigned a, unsigned b) {
            return (a * alpha + b * (255 - alpha) + 127) / 255;
        });
    }
    dest = (source & state.write_mask) | (dest & ~state.write_mask);
}

// The full batch has already been validated for equal W, Z and diffuse
// color. Resolve each half independently, including collapsed edges.
template<class Tint>
void triangle(const Nv2aRasterState& state, const Nv2aTexture& texture,
              Vertex a, Vertex b, Vertex c, uint32_t z, Tint tint) {
    const auto edge = [](Vertex p, Vertex q, double x, double y) {
        return (double(q.x)-p.x)*(y-p.y) - (double(q.y)-p.y)*(x-p.x);
    };
    const double area = edge(a,b,c.x,c.y);
    if (area == 0) return;
    if (area < 0) std::swap(b,c);
    const auto inside = [](double value, Vertex p, Vertex q) {
        return value > 0 || (value == 0 && (q.y < p.y || (q.y == p.y && q.x > p.x)));
    };
    const int left = std::max(0, int(std::floor(std::min({a.x,b.x,c.x}))));
    const int right = std::min(int(state.color.width), int(std::ceil(std::max({a.x,b.x,c.x}))));
    const int top = std::max(0, int(std::floor(std::min({a.y,b.y,c.y}))));
    const int bottom = std::min(int(state.color.height), int(std::ceil(std::max({a.y,b.y,c.y}))));
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            const double wa = edge(b,c,x+.5,y+.5), wb = edge(c,a,x+.5,y+.5), wc = edge(a,b,x+.5,y+.5);
            if (!inside(wa,b,c) || !inside(wb,c,a) || !inside(wc,a,b)) continue;
            const auto tap = [&](float p, float q, float r, unsigned extent) {
                const float pos = float((p*wa + q*wb + r*wc) / std::abs(area));
                return nv2a_tap(texture.pitched() ? pos : pos * extent, extent, texture.bilinear);
            };
            const auto u = tap(a.u,b.u,c.u,texture.width);
            const auto v = tap(a.v,b.v,c.v,texture.height);
            const auto pixel = nv2a_sample(u,v,[&](unsigned tx, unsigned ty) { return texture.texel(tx,ty); });
            fragment(state,x,y,z,tint(pixel));
        }
    }
}

} // namespace

bool nv2a_draw_quads(const Nv2aRasterState& state, std::span<const uint32_t> words,
                     Nv2aInlineLayout layout, const Nv2aTexture& texture) {
    const size_t stride = layout.specular ? 8 : 7;
    const size_t group = 4 * stride;
    if (words.empty() || words.size() % group || (layout.strip && words.size() != group) ||
        !state.color.valid() || !texture.word_count() || texture.data.size() < texture.word_count() ||
        state.alpha_function < 0x200 || state.alpha_function > 0x207 ||
        (!state.depth.pixels.empty() && (!state.depth.valid() ||
            state.depth_function < 0x200 || state.depth_function > 0x207 ||
            state.depth.width != state.color.width || state.depth.height != state.color.height))) return false;

    // Validate the whole draw before touching a target. A strip's fourth
    // vertex is diagonally opposite the first, a quad's third vertex is.
    const auto vertex = [&](size_t i) { return read_vertex(&words[i], layout.specular); };
    const size_t opposite = (layout.strip ? 3 : 2) * stride;
    std::vector<size_t> split;
    for (size_t i = 0; i < words.size(); i += group) {
        const auto a = vertex(i), c = vertex(i + opposite);
        if (a.z < 0 || a.z > 1 ||
            !std::isfinite(a.w) || a.w <= 0) return false;
        unsigned corners = 0;
        bool rectangle = a.x != c.x && a.y != c.y;
        for (size_t j = i; j < i + group; j += stride) {
            const auto v = vertex(j);
            if (v.w != a.w || v.z != a.z || v.color != a.color ||
                (layout.specular && (words[j + 5] & 0xFFFFFF))) return false;
            for (float f : {v.x, v.y, v.u, v.v}) if (!std::isfinite(f) || std::abs(f) > 65536) return false;
            if ((v.x != a.x && v.x != c.x) || (v.y != a.y && v.y != c.y) ||
                v.u != (v.x == a.x ? a.u : c.u) || v.v != (v.y == a.y ? a.v : c.v)) rectangle = false;
            corners |= 1u << ((v.x == a.x ? 1 : 0) | (v.y == a.y ? 2 : 0));
        }
        if (!rectangle || corners != 15) {
            if (layout.strip) return false;
            split.push_back(i);
        }
    }

    auto next_split = split.begin();
    const bool solid = texture.width == 1 && texture.height == 1;
    std::vector<Nv2aTap> columns;
    std::vector<uint32_t> rows[2];
    const auto overlaps = [&](std::span<uint32_t> target) {
        if (target.empty()) return false;
        const auto start = reinterpret_cast<uintptr_t>(texture.data.data());
        const auto base = reinterpret_cast<uintptr_t>(target.data());
        return start < base + target.size_bytes() && base < start + texture.data.size_bytes();
    };
    const bool reusable = texture.bilinear && !overlaps(state.color.pixels) &&
                          !overlaps(state.depth.pixels);
    for (size_t i = 0; i < words.size(); i += group) {
        const auto a = vertex(i), c = vertex(i + opposite);
        const uint32_t z = std::lround(a.z * 0xFFFFFF);
        const auto tint = [&](uint32_t pixel) {
            return a.color == 0xFFFFFFFF ? pixel : nv2a_channels(pixel, a.color, [](unsigned p, unsigned q) {
                return (p * q + 127) / 255;
            });
        };
        if (next_split != split.end() && *next_split == i) {
            ++next_split;
            triangle(state,texture,a,vertex(i+stride),c,z,tint);
            triangle(state,texture,a,c,vertex(i+3*stride),z,tint);
            continue;
        }
        const int left = std::max(0, int(std::ceil(std::min(a.x, c.x))));
        const int right = std::min(int(state.color.width), int(std::ceil(std::max(a.x, c.x))));
        const int top = std::max(0, int(std::ceil(std::min(a.y, c.y))));
        const int bottom = std::min(int(state.color.height), int(std::ceil(std::max(a.y, c.y))));
        if (left >= right || top >= bottom) continue;
        if (solid) {
            const auto source = tint(texture.texel(0, 0));
            for (int y = top; y < bottom; ++y)
                for (int x = left; x < right; ++x) fragment(state, x, y, z, source);
            continue;
        }
        // Interpolate UV at pixel centers. The bilinear tap then subtracts
        // half a texel to locate the first neighbor.
        columns.resize(right - left);
        for (int x = left; x < right; ++x) {
            const float u = std::lerp(a.u, c.u, (x + 0.5f - a.x) / (c.x - a.x));
            columns[x - left] = nv2a_tap(texture.pitched() ? u : u * texture.width, texture.width, texture.bilinear);
        }
        // Adjacent bilinear samples share horizontally filtered rows.
        // Restrict caching to wide quads and disjoint read/write surfaces.
        const bool cache = reusable && right - left >= 64 && bottom - top >= 4;
        uint32_t tags[2] = {texture.height, texture.height};
        const auto fetch = [&](unsigned ty) {
            auto& tag = tags[ty & 1];
            auto& pixels = rows[ty & 1];
            if (tag != ty) {
                tag = ty;
                pixels.resize(columns.size());
                for (size_t j = 0; j < columns.size(); ++j) {
                    const auto& tap = columns[j];
                    const auto p = texture.texel(tap.first, ty);
                    pixels[j] = tap.weight ? nv2a_mix(p, texture.texel(tap.second, ty), tap.weight) : p;
                }
            }
            return pixels.data();
        };
        for (int y = top; y < bottom; ++y) {
            const float v = std::lerp(a.v, c.v, (y + 0.5f - a.y) / (c.y - a.y));
            const auto row = nv2a_tap(texture.pitched() ? v : v * texture.height, texture.height, texture.bilinear);
            if (cache) {
                const auto* first = fetch(row.first);
                const auto* second = row.weight ? fetch(row.second) : nullptr;
                for (int x = left; x < right; ++x) {
                    const auto j = x - left;
                    const auto p = second ? nv2a_mix(first[j], second[j], row.weight) : first[j];
                    fragment(state, x, y, z, tint(p));
                }
                continue;
            }
            for (int x = left; x < right; ++x) {
                const auto pixel = nv2a_sample(columns[x - left], row, [&](unsigned tx, unsigned ty) {
                    return texture.texel(tx, ty);
                });
                fragment(state, x, y, z, tint(pixel));
            }
        }
    }
    return true;
}

} // namespace xbe::kernel
