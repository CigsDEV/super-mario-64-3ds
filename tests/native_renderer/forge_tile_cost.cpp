// Compare the game's 2x screen upload with contiguous PICA tile writes.
#include "interface_image.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef __3DS__
#include <3ds.h>
#include "port.h"
#endif

namespace {
using Word = std::uint32_t;
constexpr unsigned width = 256, height = 192, texture_words = 512 * 512;
std::array<Word, width * height> pixels;

void tile_contiguous(const Word* image, Word* texture, unsigned first, unsigned end) {
    // A GPU tile covers 4x4 source pixels. Write each cache line in address order.
    // All callers upload whole 8-row bands.
    for (unsigned y = end; y > first; y -= 4) {
        const auto* bottom = image + (y - 1) * width;
        auto* target = texture + ((512 - y * 2) / 8) * 64 * 64;
        for (unsigned x = 0; x < width; x += 4) {
            for (unsigned quadrant_y = 0; quadrant_y < 2; ++quadrant_y) {
                const auto* lower = bottom - quadrant_y * 2 * width + x;
                for (unsigned quadrant_x = 0; quadrant_x < 4; quadrant_x += 2) {
                    for (unsigned row = 0; row < 2; ++row) {
                        const auto* pair = lower - row * width + quadrant_x;
                        for (unsigned col = 0; col < 2; ++col) {
                            const Word rgba = (pair[col] << 8) | (pair[col] >> 24);
                            std::fill_n(target, 4, rgba);
                            target += 4;
                        }
                    }
                }
            }
        }
    }
}

std::uint64_t tick() {
#ifdef __3DS__
    return svcGetSystemTick();
#else
    return std::chrono::steady_clock::now().time_since_epoch().count();
#endif
}

struct Sample {
    unsigned pass, first, end, candidate_first, candidate_buffer;
    std::uint64_t reference, candidate;
};

bool compare(FILE* file, Word* a, Word* b) {
    if (!a || !b) return false;
    std::array<Sample, 48> samples{};
    unsigned used = 0;
    Word seed = 0x154d3634;
    for (unsigned pass = 0; pass < 16; ++pass) {
        for (auto& p : pixels) { seed = seed * 1664525u + 1013904223u; p = seed; }
        for (unsigned bands : {1u, 4u, 24u}) {
            const unsigned first = 8 * ((pass * 7) % (25 - bands));
            const unsigned end = first + 8 * bands;
            auto* candidate = (pass & 2) ? a : b;
            auto* control = (pass & 2) ? b : a;
            std::fill_n(control, texture_words, 0x1e517e57u);
            std::fill_n(candidate, texture_words, 0x1e517e57u);
            const auto ref = [&]{sm64ds::render::tile_frame_rows_2x(pixels.data(), control, first, end);};
            const auto variant = [&]{tile_contiguous(pixels.data(), candidate, first, end);};
            const auto start = tick();
            if (pass & 1) variant(); else ref();
            const auto middle = tick();
            if (pass & 1) ref(); else variant();
            const auto finish = tick();
            if (std::memcmp(candidate, control, texture_words * sizeof(Word))) return false;
            samples[used++] = {pass, first, end, pass & 1, unsigned(candidate == a),
                (pass & 1) ? finish - middle : middle - start,
                (pass & 1) ? middle - start : finish - middle};
        }
    }
    if (std::fputs("pass,first,end,candidate_first,candidate_buffer_a,reference_ticks,candidate_ticks\n", file) < 0) return false;
    for (const auto& s : samples)
        if (std::fprintf(file, "%u,%u,%u,%u,%u,%" PRIu64 ",%" PRIu64 "\n",
            s.pass, s.first, s.end, s.candidate_first, s.candidate_buffer,
            s.reference, s.candidate) < 0) return false;
    return true;
}
}

int main() {
#ifdef __3DS__
    if (!ft_begin()) return 1;
    bool newer = true;
    auto* a = static_cast<Word*>(linearAlloc(texture_words * sizeof(Word)));
    auto* b = static_cast<Word*>(linearAlloc(texture_words * sizeof(Word)));
    auto* file = std::fopen(FT_OUTPUT "/tiles.csv", "wb");
    bool ok = file && R_SUCCEEDED(APT_CheckNew3DS(&newer)) && !newer && compare(file, a, b);
    if (file && std::fclose(file)) ok = false;
    linearFree(a);
    linearFree(b);
    return ft_finish(ok, "SM64DS Old screen tile order comparison") ? 0 : 1;
#else
    static std::array<Word, texture_words> a, b;
    return compare(stdout, a.data(), b.data()) ? 0 : 1;
#endif
}
