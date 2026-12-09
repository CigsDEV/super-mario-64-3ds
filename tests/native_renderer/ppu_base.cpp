// Compare the native background pass against retail composition with an empty
// geometry buffer. Link to the same numbered PPU that the gameplay CIA uses.
#include "ntr/ppu.h"
#include <cstdio>
#include <cstring>
#ifdef __3DS__
#include <3ds.h>
#include "port.h"
#endif

namespace {
ntr::PpuPreparedScene scene{};
ntr::Framebuffer zero{}, reference{}, actual{};
ntr::PpuWindowCut cut{};
unsigned random_state = 1059;
unsigned random_word() {
    random_state = random_state * 1664525u + 1013904223u;
    return random_state;
}

bool compare(FILE* file) {
    cut.count = 2;
    cut.color = 0xff257793;
    cut.rects[0] = {1, 60, 31, 120};
    cut.rects[1] = {220, 256, 186, 192};
    for (unsigned y = 0; y < ntr::SCREEN_H; ++y) {
        for (unsigned x = 0; x < ntr::SCREEN_W; ++x) {
            const auto i = y * ntr::SCREEN_W + x;
            scene.front.px[y][x] = random_word();
            scene.back.px[y][x] = random_word();
            scene.front_priority[i] = random_word() % 5;
            scene.back_priority[i] = random_word() % 5;
            scene.back_layer[i] = random_word() % 6;
            scene.window_mask[i] = random_word() >> 26;
            scene.front_obj_alpha[i] = random_word() % 18;
        }
    }
    unsigned frames = 0;
    for (unsigned shape = 0; shape < 32; ++shape) {
        scene.blank = (shape & 1) != 0;
        scene.has_geometry = (shape & 2) != 0;
        scene.has_obj_alpha = (shape & 4) != 0;
        scene.has_windows = (shape & 8) != 0;
        for (auto& layer : scene.front_layer) {
            layer = random_word() % 6;
            if (layer == 4 && scene.has_obj_alpha) layer |= 128;
        }
        for (unsigned mode = 0; mode < 4; ++mode) {
            for (unsigned targets : {0u, 0x101u, 0x103fu, 0x3f3fu}) {
                scene.blend = (mode << 6) | targets;
                scene.alpha = random_word() & 0x1f1f;
                scene.brightness = random_word() & 31;
                scene.master = random_word() & 0xc01f;
                scene.geometry_priority = random_word() & 3;
                ntr::PpuPreparedCandidates pixels{scene, scene.front};
                pixels.state.window_cut = shape & 16 ? &cut : nullptr;
                ntr::ppu_compose_candidates(pixels, zero, reference, false);
                ntr::ppu_compose_2d_base(pixels, actual);
                if (std::memcmp(&reference, &actual, sizeof(actual)) != 0) {
                    std::fprintf(file, "mismatch shape=%u mode=%u targets=%u\n", shape, mode, targets);
                    return false;
                }
                ++frames;
            }
        }
    }
    return std::fprintf(file, "frames=%u pixels=%u mismatches=0\n", frames,
                        frames * ntr::SCREEN_W * ntr::SCREEN_H) > 0;
}
}
int main() {
#ifdef __3DS__
    if (!ft_begin()) return 1;
    bool new_model = true;
    FILE* file = std::fopen(FT_OUTPUT "/pixels.txt", "wb");
    bool ok = file && R_SUCCEEDED(APT_CheckNew3DS(&new_model)) && !new_model && compare(file);
    if (file && std::fclose(file)) ok = false;
    return ft_finish(ok, "SM64DS 2D background comparison; see pixels.txt") ? 0 : 1;
#else
    return compare(stdout) ? 0 : 1;
#endif
}
