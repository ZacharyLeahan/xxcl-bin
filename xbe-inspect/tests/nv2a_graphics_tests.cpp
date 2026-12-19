#include "../src/kernel/nv2a_graphics.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include "../src/kernel/nv2a_raster.hpp"
#include <limits>
#include <cstdlib>
#include <iostream>

using namespace xbe::kernel;

namespace {
void check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

struct Fixture {
    std::array<uint32_t, 2048> ramin{};
    std::array<uint32_t, 4096> ram{};
    Nv2aMemory memory{ramin, ram};
    Nv2aDmaObjectWords push{Nv2aDmaObjectStatus::ok, 0xB002, 0xFFF, 0};
    Nv2aGraphics graphics;

    Fixture() {
        ramin[2] = 1;
        ramin[3] = 0x80010100;
        ramin[0x1000 / 4] = 0x97;
        ramin[4] = 2;
        ramin[5] = 0x80000101;
        ramin[0x1010 / 4] = 0xB03D;
        ramin[0x1014 / 4] = sizeof(ram) - 1;
    }

    Nv2aSubmission send(uint32_t method, std::initializer_list<uint32_t> data) {
        ram[0] = method | (data.size() << 18);
        std::copy(data.begin(), data.end(), ram.begin() + 1);
        return graphics.step(memory, push, 0, (data.size() + 1) * 4);
    }
    void write(uint32_t method, std::initializer_list<uint32_t> data) {
        const auto result = send(method, data);
        if (result.result != Nv2aResult::executed) std::cerr << std::hex << method << '\n';
        check(result.next_get == (data.size() + 1) * 4, "valid packet did not advance GET");
    }
    void setup() {
        write(0, {1});
        write(0x194, {2, 2});
        write(0x200, {3 << 16, 2 << 16, 0x128, 0x00100010, 0x1000, 0x2000});
        write(0x1D98, {0x00020000, 0x00010000});
    }
};

void boundaries() {
    Fixture f;
    f.ram[0] = 1 << 18;
    f.ram[1] = 1;
    check(f.graphics.step(f.memory, f.push, 0, 4).next_get == 0, "PUT inside packet");
    f.push.limit = 6;
    check(f.graphics.step(f.memory, f.push, 0, 8).next_get == 0, "short DMA object");
    f.push.limit = 0xFFF;
    check(f.send(0x1D90, {42}).next_get == 0, "unbound subchannel");
    f.memory.channel = 1;
    check(f.send(0, {1}).next_get == 0, "wrong RAMHT channel");
    f.memory.channel = 0;
    f.ramin[3] &= 0x7FFFFFFF;
    check(f.send(0, {1}).next_get == 0, "invalid RAMHT entry");
    f.ramin[3] |= 0x80000000;
    f.setup();
    f.write(0x1E20, {0x11223344, 0x55667788});
    f.write(0x17F8, {0});
    f.write(0x1A20, {0, 0, 0, 0x3f800000});
    f.write(0x1AC0, {0, 0, 0, 0x3f800000});
    f.write(0x1714, {0});
    f.write(0x1D8C, {1});
    f.write(0x100, {0xFAB});
    check(f.graphics.take_finished_buffer() == 1 && !f.graphics.take_finished_buffer(),
          "software frame method must deliver parameter A exactly once");
    check(f.send(0x1A00, {0}).next_get == 0, "position must not be silently ignored");
    check(f.send(0x17F4, {0}).next_get == 0, "unknown clip state");
    check(f.send(0x1E28, {0}).next_get == 0, "unexpected final combiner state");
    check(f.send(0x2000 | 0x1D90, {42}).next_get == 0, "binding leaked across subchannels");
    check(f.send(0x1FFC, {1}).next_get == 0, "unknown method");
    check(f.send(0x1810, {1}).next_get == 0, "unsupported draw");
    f.write(0x40000000 | 0x1D90, {0x1234, 0x5678});
    check(f.send(0x1D90, {0xBAD, 0xF0, 1}).next_get == 0, "effect before packet end");
    f.write(0x1D94, {0xF0});
    check(f.ram[1024] == 0x5678, "partial state change on rejected packet");
}

void surfaces() {
    Fixture f;
    f.setup();
    f.write(0x1D8C, {0x456789AB, 0xFF001122, 3});
    check(f.graphics.take_frame().pixels.empty(), "depth only must not publish pixels");
    check(f.ram[2048] == 0x456789AB && !f.ram[2051], "Z24S8 pitch");
    f.write(0x1D94, {0xF0});
    f.write(0x1D98, {0xFFFF0001, 0x00010001});
    f.write(0x1D8C, {0x12345678, 0x99123456, 0x51});
    const auto frame = f.graphics.take_frame();
    check(frame.width == 3 && frame.height == 2 && frame.pixels.size() == 6, "frame shape");
    check(f.ram[1027] == 0 && f.ram[1028] == 0xFF001122 &&
          f.ram[1029] == 0xFF121156 && frame.pixels[5] == 0xFF121156, "masked clip and pitch");
    check(f.ram[2053] == 0x123456AB, "depth preserves stencil");
    f.write(0x214, {0x3FF0});
    check(f.send(0x1D90, {0, 0xF3}).next_get == 0 && f.ram[1029] == 0xFF121156,
          "invalid depth target must not modify color");
    f.write(0x20C, {8});
    check(f.send(0x1D94, {0xF0}).next_get == 0, "short color pitch");
    check(f.graphics.take_frame().pixels.empty(), "no duplicate or failed publication");
}

void narrow_surfaces() {
    Fixture f;
    f.setup();
    f.write(0x208, {0x113, 0x000C000C});
    f.ram[1025] = 0x12344321;
    f.ram[2049] = 0x56781234;
    f.write(0x1D8C, {0xFFFF, 0xF800, 0xF3});
    check(f.ram[1024] == 0xF800F800 && f.ram[1025] == 0x1234F800 && !f.ram[1026] &&
          f.ram[1027] == 0xF800F800, "RGB565 odd row and pitch");
    check(f.ram[2048] == ~0u && f.ram[2049] == 0x5678FFFF && !f.ram[2050], "Z16 padding");
    f.write(0x1D98, {0x00010001, 0});
    f.write(0x1D8C, {0, 0xFFFF, 0x22});
    const auto frame = f.graphics.take_frame();
    check(f.ram[1024] == 0xFFE0F800 && f.ram[2048] == ~0u, "RGB565 masked channels, no stencil");
    check(frame.pixels.size() == 6 && frame.pixels[0] == 0xFFFF0000 && frame.pixels[1] == 0xFFFFFF00 &&
          frame.pixels[5] == 0xFFFF0000, "RGB565 scanout expansion");
}

void semaphore() {
    Fixture f;
    f.write(0, {1});
    f.write(0x1A4, {2});
    f.ramin[0x1010 / 4] = 0x0200B03D;
    f.ramin[0x1014 / 4] = 7;
    f.ramin[0x1018 / 4] = 0x1003;
    f.write(0x1D6C, {4, 42});
    check(f.ram[0x1024 / 4] == 42, "DMA frame, adjust, offset and inclusive limit");
    check(f.send(0x1D6C, {8, 43}).next_get == 0 && !f.ram[0x1028 / 4], "semaphore bounds");
    f.write(0x1D70, {44});
    check(f.ram[0x1024 / 4] == 44 && f.graphics.releases() == 2, "semaphore rollback");
    f.ramin[0x1010 / 4] = 0x0202B03D;
    f.write(0x1D70, {45});
    check(f.ram[0x1024 / 4] == 45, "system RAM semaphore");
    f.ramin[0x1018 / 4] = sizeof(f.ram);
    check(f.send(0x1D70, {46}).next_get == 0, "outside system RAM");
    f.ramin[0x1018 / 4] = 0x1003;
    f.ramin[0x1010 / 4] = 0x0200B002;
    check(f.send(0x1D70, {99}).next_get == 0, "read-only DMA target");
}

void flips() {
    Fixture f;
    f.setup();
    f.write(0x120, {1, 0, 2});
    f.write(0x1D90, {0xFFAA1100, 0xF0});
    check(f.graphics.take_frame().pixels.empty(), "unflipped back buffer became visible");
    f.write(0x12C, {0});
    check(f.send(0x130, {0}).result == Nv2aResult::incomplete, "full flip queue must wait");
    f.graphics.vblank();
    f.write(0x130, {0});
    f.write(0x1D90, {0xFF223344, 0xF0});
    const auto first = f.graphics.take_frame();
    check(first.flip == 1 && first.pixels.size() == 6 && first.pixels.back() == 0xFFAA1100,
          "guest overwrote the presented snapshot");
    f.write(0x12C, {0});
    const auto second = f.graphics.take_frame();
    check(second.flip == 2 && second.pixels.front() == 0xFF223344, "next flip");
    check(f.graphics.take_frame().pixels.empty(), "duplicate presentation");
}

void sampling() {
    const std::array<uint32_t, 2> block{0x001FF800, 0xE4};
    check(nv2a_dxt1_texel(block, 0) == 0xFFFF0000 &&
          nv2a_dxt1_texel(block, 1) == 0xFF0000FF &&
          nv2a_dxt1_texel(block, 2) == 0xFFAA0055 &&
          nv2a_dxt1_texel(block, 3) == 0xFF5500AA, "DXT1 four-color palette");
    const std::array<uint32_t, 2> alpha{0xFFFF0000, 0xE4};
    check(nv2a_dxt1_texel(alpha, 2) == 0xFF7F7F7F && !nv2a_dxt1_texel(alpha, 3),
          "DXT1 transparent palette");
    std::array<uint32_t, 8> blocks{
        0x76543210, 0xFEDCBA98, 0xFFFF0000, 0xFFFFFFFF,
        0xFFFFFFFF, 0xFFFFFFFF, 0x0000F800, 0};
    Nv2aTexture compressed{TextureFormat::dxt3, 8, 4, blocks, false};
    check(compressed.word_count() == 8 && compressed.texel(4, 0) == 0xFFFF0000,
          "DXT3 second block");
    for (unsigned i = 0; i < 16; ++i) {
        check(compressed.texel(i % 4, i / 4) == ((i * 17) << 24 | 0xAAAAAA),
              "DXT3 explicit alpha and four-color palette");
    }
    compressed.data = std::span(blocks).first<7>();
    check(compressed.texel(4, 0) == 0, "truncated alpha block");
    compressed = {TextureFormat::dxt5, 4, 4, blocks, false};
    blocks[0] = 0x800200E0; // 224 to 0, index 2 at pixel 0 and 7 across words at pixel 5
    blocks[1] = 3;
    check(compressed.word_count() == 4 && compressed.texel(0, 0) == 0xC0AAAAAA &&
          compressed.texel(1, 1) == 0x20AAAAAA, "DXT5 eight-alpha mode");
    blocks[0] = 0x003EE000; // 0 to 224, indices 6, 7
    check(compressed.texel(0, 0) == 0x00AAAAAA && compressed.texel(1, 0) == 0xFFAAAAAA,
          "DXT5 six-alpha mode");
    std::array<uint32_t, 8> pixels{0, 1, 4, 5, 2, 3, 6, 7};
    Nv2aTexture t{TextureFormat::argb, 4, 2, pixels, false};
    for (unsigned i = 0; i < 8; ++i) check(t.texel(i % 4, i / 4) == i, "wide swizzle");
    t.width = 2;
    t.height = 4;
    check(t.texel(0, 2) == 2 && t.texel(1, 3) == 7, "tall swizzle");
    t = {TextureFormat::linear_xrgb, 3, 2, pixels, false, 4};
    check(t.word_count() == 7 && t.texel(0, 1) == 0xFF000002, "pitched XRGB");
    t.stride = 2;
    check(!t.word_count(), "row shorter than width");

    std::array<uint32_t, 2> src{0xFF000000, 0xFFFFFFFF};
    std::array<uint32_t, 4> dst{0, 0, 0, 0x12345678};
    std::array<Nv2aVertex, 4> vertices{{{-0.5f, -0.5f, 0, 0}, {2.5f, -0.5f, 2, 0},
                                        {-0.5f, 0.5f, 0, 1}, {2.5f, 0.5f, 2, 1}}};
    check(nv2a_blit({src, 2, 1, 2}, {dst, 3, 1, 4}, vertices, 0xFFFFFF, true),
          "linear scaling");
    check(dst[0] == 0 && dst[1] == 0x808080 && dst[2] == 0xFFFFFF && dst[3] == 0x12345678,
          "bilinear taps, component mask or padding");
    check(!nv2a_blit({dst, 2, 1, 2}, {dst, 3, 1, 4}, vertices, ~0u, false), "overlapping blit");
    vertices[0].x = std::numeric_limits<float>::quiet_NaN();
    check(!nv2a_blit({src, 2, 1, 2}, {dst, 3, 1, 4}, vertices, ~0u, false), "non-finite vertex");
}

void quad_pixel_centers() {
    constexpr uint32_t z = 0, one = 0x3F800000, two = 0x40000000, white = 0xFFFFFFFF;
    const std::array<uint32_t, 28> quad{
        z,   z,   z, one, white, z,   z,
        two, z,   z, one, white, two, z,
        two, two, z, one, white, two, two,
        z,   two, z, one, white, z,   two};
    const std::array<uint32_t, 4> texels{0xFF112233, 0xFF445566, 0xFF778899, 0xFFAABBCC};
    std::array<uint32_t, 4> pixels{};
    const Nv2aRasterState state{{pixels, 2, 2, 2}, {}, white, 0x207, 0, 0x207, false, false};
    const Nv2aTexture source{TextureFormat::linear_argb, 2, 2, texels, true, 2};
    check(nv2a_draw_quads(state, quad, {}, source) && pixels == texels,
          "1:1 bilinear quad must sample each texel center");
}

void scaled_bilinear_quad() {
    constexpr uint32_t z = 0, one = 0x3F800000, two = 0x40000000, white = 0xFFFFFFFF;
    constexpr uint32_t width = 0x42800000, height = 0x40800000; // 64 x 4
    const std::array<uint32_t, 28> quad{
        z,     z,      z, one, white, z,   z,
        width, z,      z, one, white, two, z,
        width, height, z, one, white, two, two,
        z,     height, z, one, white, z,   two};
    std::array<uint32_t, 4> texels{0xFF000000, white, white, 0xFF000000};
    std::array<uint32_t, 64 * 4> pixels{};
    const Nv2aRasterState state{{pixels, 64, 4, 64}, {}, white, 0x207, 0, 0x207, false, true};
    const Nv2aTexture source{TextureFormat::linear_argb, 2, 2, texels, true, 2};
    check(nv2a_draw_quads(state, quad, {}, source) &&
          pixels[0] == 0xFF000000 && pixels[64] == 0xFF404040 &&
          pixels[128] == 0xFFBFBFBF && pixels[192] == white && pixels.back() == 0xFF000000,
          "bilinear interpolation across shared rows");
    texels.fill(0);
    const auto previous = pixels;
    check(nv2a_draw_quads(state, quad, {}, source) && pixels == previous,
          "transparent second draw must preserve destination");
}

void collapsed_border() {
    // A nine-slice corner can collapse to two points with distinct UVs.
    // Actual dialog vertex pattern, translated to a 2x2 test surface.
    constexpr uint32_t z = 0, one = 0x3F800000, two = 0x40000000, white = 0xFFFFFFFF;
    std::array<uint32_t, 56> words{
        z,   z,   z, one, white, z,   z,
        z,   z,   z, one, white, one, z,
        one, one, z, one, white, one, one,
        one, one, z, one, white, z,   one,
        one, one, z, one, white, z,   z,
        two, one, z, one, white, one, z,
        two, two, z, one, white, one, one,
        one, two, z, one, white, z,   one};
    std::array<uint32_t, 1> texels{0x80FFFFFF};
    std::array<uint32_t, 4> pixels{};
    const Nv2aRasterState state{{pixels, 2, 2, 2}, {}, white, 0x207, 0, 0x207, false, true};
    const Nv2aTexture source{TextureFormat::argb, 1, 1, texels, true};
    check(nv2a_draw_quads(state, words, {}, source) &&
          pixels == std::array<uint32_t,4>{0,0,0,0x40808080},
          "collapsed corner must not reject or paint over neighboring quads");
    // A repeated corner leaves one triangle covering only the top-left pixel.
    words[7] = two;
    words[14] = words[21] = z;
    words[15] = words[22] = two;
    pixels.fill(0);
    check(nv2a_draw_quads(state, words, {}, source) &&
          pixels == std::array<uint32_t,4>{0x40808080,0,0,0x40808080},
          "half-collapsed border must draw remaining triangle once");
    pixels.fill(0);
    words[55] = 0x7FC00000;
    check(!nv2a_draw_quads(state, words, {}, source) && pixels == std::array<uint32_t,4>{},
          "invalid UV in second quad must reject before any fragment");
}

void split_quad_coverage() {
    constexpr uint32_t white = 0xFFFFFFFF;
    const auto quad = [](std::array<std::array<float, 2>, 4> positions) {
        std::array<uint32_t, 28> words{};
        for (size_t i = 0; i < positions.size(); ++i) {
            const auto [x, y] = positions[i];
            words[i*7] = std::bit_cast<uint32_t>(x);
            words[i*7+1] = std::bit_cast<uint32_t>(y);
            words[i*7+3] = std::bit_cast<uint32_t>(1.0f);
            words[i*7+4] = white;
            words[i*7+5] = std::bit_cast<uint32_t>(x);
            words[i*7+6] = std::bit_cast<uint32_t>(y);
        }
        return words;
    };
    std::array<uint32_t, 16> pixels{};
    const std::array<uint32_t, 1> texels{0x80FFFFFF};
    const Nv2aRasterState state{{pixels, 4, 4, 4}, {}, white, 0x207, 0, 0x207, false, true};
    const Nv2aTexture source{TextureFormat::argb, 1, 1, texels, true};
    // Convex trapezoid: pixel centers on the shared 0-2 diagonal must be
    // blended once, not zero or twice. Top and left outer edges are inclusive.
    auto words = quad({{{0,0}, {4,0}, {3,3}, {0,3}}});
    check(nv2a_draw_quads(state, words, {}, source), "trapezoid fallback rejected");
    const std::array<uint32_t, 16> expected{
        0x40808080,0x40808080,0x40808080,0x40808080,
        0x40808080,0x40808080,0x40808080,0,
        0x40808080,0x40808080,0x40808080,0,
        0,0,0,0};
    check(pixels == expected, "split diagonal must have exactly one owner");
    for (size_t j = 0; j < 7; ++j) std::swap(words[7+j], words[21+j]);
    pixels.fill(0);
    check(nv2a_draw_quads(state, words, {}, source) && pixels == expected,
          "reversed winding must preserve edge coverage");

    words = quad({{{0.5f,0.5f}, {2.5f,0.5f}, {0.5f,2.5f}, {0.5f,2.5f}}});
    pixels.fill(0);
    const std::array<uint32_t, 16> fractional{
        0x40808080,0x40808080,0,0, 0x40808080,0,0,0, 0,0,0,0, 0,0,0,0};
    check(nv2a_draw_quads(state, words, {}, source) && pixels == fractional,
          "pixel-center top-left rule must include top/left but exclude hypotenuse");
    auto unsupported = words;
    unsupported[10] = std::bit_cast<uint32_t>(2.0f);
    std::array<uint32_t, 56> batch{};
    std::copy(words.begin(), words.end(), batch.begin());
    const auto reject = [&](const char* message) {
        std::copy(unsupported.begin(), unsupported.end(), batch.begin()+28);
        pixels.fill(0x12345678);
        check(!nv2a_draw_quads(state, batch, {}, source) &&
              std::all_of(pixels.begin(), pixels.end(), [](auto p) { return p == 0x12345678; }), message);
    };
    reject("varying W in later fallback must reject entire batch");
    unsupported = words;
    unsupported[9] = std::bit_cast<uint32_t>(0.5f);
    reject("varying Z in later fallback must reject entire batch");
    unsupported = words;
    unsupported[11] = 0;
    reject("varying diffuse in later fallback must reject entire batch");
    pixels.fill(0);
    check(!nv2a_draw_quads(state, words, {true, false}, source) &&
          pixels == std::array<uint32_t,16>{}, "nonrectangular strips remain unsupported");
    auto invalid_state = state;
    invalid_state.alpha_function = 0x208;
    check(!nv2a_draw_quads(invalid_state, words, {}, source) &&
          pixels == std::array<uint32_t,16>{}, "fallback must not bypass unsupported alpha state");
    std::array<uint32_t, 16> depth{};
    invalid_state = state;
    invalid_state.depth = {depth, 4, 4, 4};
    invalid_state.depth_write = true;
    check(!nv2a_draw_quads(invalid_state, batch, {}, source) &&
          pixels == std::array<uint32_t,16>{} && depth == std::array<uint32_t,16>{},
          "late rejection must preserve both depth and color");
    for (const auto positions : {
             std::array<std::array<float,2>,4>{{{1,1},{1,1},{1,1},{1,1}}},
             std::array<std::array<float,2>,4>{{{0,0},{1,1},{2,2},{3,3}}},
             std::array<std::array<float,2>,4>{{{-4,-4},{-1,-4},{-2,-1},{-4,-1}}}}) {
        check(nv2a_draw_quads(state, quad(positions), {}, source) &&
              pixels == std::array<uint32_t,16>{}, "collapsed or clipped fallback must have no coverage");
    }

    // The remaining triangle uses the same pixel-center UV convention as
    // rectangular draws, for both normalized and pitched coordinates.
    words = quad({{{0,0}, {4,0}, {0,4}, {0,4}}});
    const std::array<uint32_t, 4> colored{0xFF112233,0xFF445566,0xFF778899,0xFFAABBCC};
    for (bool pitched : {false, true}) {
        auto textured = words;
        for (size_t i = 0; i < 4; ++i) {
            textured[i*7+5] = std::bit_cast<uint32_t>((i == 1 ? 1.0f : 0.0f) * (pitched ? 2 : 1));
            textured[i*7+6] = std::bit_cast<uint32_t>((i >= 2 ? 1.0f : 0.0f) * (pitched ? 2 : 1));
        }
        pixels.fill(0);
        const Nv2aTexture texture{pitched ? TextureFormat::linear_argb : TextureFormat::argb,
                                  2, 2, colored, false, 2};
        check(nv2a_draw_quads(state, textured, {}, texture) &&
              pixels[0] == colored[0] && pixels[2] == colored[1] &&
              pixels[8] == colored[2] && pixels[10] == 0,
              "triangle UV interpolation must sample pixel centers");
    }
}

void inline_draw() {
    const std::array<uint32_t, 2> coverage{0xFF800100, 0x40201008};
    Nv2aTexture glyph{TextureFormat::alpha8, 4, 2, coverage, false};
    check(glyph.word_count() == 2 && glyph.texel(0, 1) == 0x80FFFFFF &&
          glyph.texel(2, 0) == 0x08FFFFFF && glyph.texel(3, 1) == 0x40FFFFFF,
          "swizzled alpha glyph coverage");
    glyph.data = glyph.data.first(1);
    check(glyph.texel(2, 0) == 0, "short glyph atlas");
    Fixture f;
    f.setup();
    f.write(0x184, {2});
    f.write(0x1D8C, {0xFFFFFFAA, 0xFF001122, 0xF3});
    f.write(0x300, {1, 0, 0, 1});
    f.write(0x33C, {0x204, 0});
    f.write(0x354, {0x201, 0x00010101, 1});
    f.write(0x1760, {0x42, 2, 2, 0x40, 2, 2, 2, 2, 2, 0x22});
    f.write(0x1B00, {0x3000, 0x02210C29, 0x10303, 0x40000000});
    f.ram[0x3000 / 4] = 0xFFFF0000;
    f.ram[0x3004 / 4] = 0x0000000D; // white then transparent on the first row
    constexpr uint32_t zero = 0, half = 0x3F000000, one = 0x3F800000, two = 0x40000000;
    constexpr uint32_t tint = 0xFF3388EE;
    f.write(0x17FC, {8});
    f.write(0x40001818, {
        zero, zero, half, one, tint, zero, zero,
        two,  zero, half, one, tint, half, zero});
    f.write(0x40001818, {
        two,  two,  half, one, tint, half, half,
        zero, two,  half, one, tint, zero, half});
    f.write(0x17FC, {0});
    check(f.graphics.draws() == 1 && f.ram[1024] == tint && f.ram[1025] == 0xFF001122,
          "split inline quad, diffuse modulation or alpha test");
    f.write(0x1760, {0x3042, 2, 2, 0x3042, 2, 2, 2, 2, 2, 0x3042});
    f.write(0x30C, {0});
    f.write(0x17FC, {8});
    f.write(0x40001818, {
        zero, zero, zero, one, one, half, zero, one, zero, zero, zero, one,
        two, zero, zero, one, one, half, zero, one, half, zero, zero, one,
        two, two, zero, one, one, half, zero, one, half, half, zero, one,
        zero, two, zero, one, one, half, zero, one, zero, half, zero, one});
    f.write(0x17FC, {0});
    check(f.ram[1024] == 0xFFFF8000, "float color and texture coordinates");
    f.write(0x1E94, {4});
    f.write(0x1B0C, {0});
    f.write(0x304, {1});
    f.write(0x344, {0x302, 0x303});
    f.write(0x350, {0x8006});
    f.write(0x17FC, {8});
    constexpr uint32_t dim = 0x3F4CCCCD;
    f.write(0x40001818, {
        zero, zero, zero, one, zero, zero, zero, dim, zero, zero, zero, one,
        two, zero, zero, one, zero, zero, zero, dim, one, zero, zero, one,
        two, two, zero, one, zero, zero, zero, dim, one, one, zero, one,
        zero, two, zero, one, zero, zero, zero, dim, zero, one, zero, one});
    f.write(0x17FC, {0});
    check(f.ram[1024] == 0xFF331A00, "80 percent black untextured overlay");
    f.write(0x304, {0});
    f.ram[1024] = tint;
    f.write(0x30C, {1});
    f.write(0x1760, {0x42, 2, 2, 0x40, 2, 2, 2, 2, 2, 0x22});
    check(f.ram[2048] == 0x800000AA && f.ram[2049] == 0xFFFFFFAA, "depth and stencil after alpha");
    f.write(0x1B00, {0x3000, 0x00011229, 0x10303, 0x40000000, 0x00100000});
    f.write(0x1B1C, {0x00030002});
    f.ram[3072] = f.ram[3073] = 0xFFFFFFFF;
    f.write(0x17FC, {6});
    f.write(0x40001818, {
        zero, zero, half, one, ~0u, zero, zero, two, zero, half, one, ~0u, two, zero,
        zero, two, half, one, ~0u, zero, two, two, two, half, one, ~0u, two, two});
    f.write(0x17FC, {0});
    check(f.ram[1024] == tint && f.ram[1025] == 0xFFFFFFFF, "depth rejection and linear strip");
    f.write(0x30C, {0});
    f.write(0x1E60, {0x11102});
    f.write(0xAC0, {0x08040000, 0x0C200120});
    f.write(0x1E40, {0xC00, 0xC00});
    f.write(0xA64, {0xFF102030});
    const auto draw_color = [&]() {
        constexpr uint32_t color = 0xFF0C728D;
        f.write(0x17FC, {6});
        f.write(0x40001818, {
            zero, zero, half, one, color, zero, zero, two, zero, half, one, color, two, zero,
            zero, two, half, one, color, zero, two, two, two, half, one, color, two, two});
        f.write(0x17FC, {0});
    };
    draw_color();
    check(f.ram[1024] == 0xFF1C92BD, "add per-channel combiner constant");
    f.write(0xA64, {0x00101010});
    draw_color();
    check(f.ram[1024] == 0xFF1C829D, "add RGB pedestal to limited-range draw");
    f.write(0x1E60, {0x11101});
    draw_color();
    check(f.ram[1024] == 0xFF0C728D, "disabled stage ignores stale constant");
    const auto unchanged = f.ram[1024];
    f.write(0x17FC, {8});
    f.write(0x40001818, {zero, zero, half, one, tint, zero, zero});
    check(f.send(0x17FC, {0}).next_get == 0 && f.ram[1024] == unchanged &&
          f.graphics.draws() == 7, "incomplete geometry must not complete or draw");
}

} // namespace

int main() {
    boundaries();
    surfaces();
    narrow_surfaces();
    semaphore();
    flips();
    sampling();
    quad_pixel_centers();
    scaled_bilinear_quad();
    collapsed_border();
    split_quad_coverage();
    inline_draw();
}
