// Included after the sealed single-visit Forge driver. Only the render worker
// writes samples. The game drains that worker before main_result saves them.
#include "ntr/ppu.h"

namespace base_cost {
struct Sample {
    unsigned window, end_window, blend, brightness, flags, first, mismatches;
    std::uint64_t start, baseline, candidate;
};
static Sample samples[256];
static unsigned count, calls;
static ntr::Framebuffer comparison;
}

extern "C" void original_base(ntr::PpuPreparedCandidates, ntr::Framebuffer&)
    asm("__real__ZN3ntr19ppu_compose_2d_baseENS_21PpuPreparedCandidatesERNS_11FramebufferE");
extern "C" void timed_base(ntr::PpuPreparedCandidates, ntr::Framebuffer&)
    asm("__wrap__ZN3ntr19ppu_compose_2d_baseENS_21PpuPreparedCandidatesERNS_11FramebufferE");

extern "C" void timed_base(ntr::PpuPreparedCandidates pixels, ntr::Framebuffer& output) {
    using namespace base_cost;
    const unsigned window = active_window.load();
    if (!window || !pixels.state.has_geometry || count == 256 || calls++ % 3) {
        original_base(pixels, output);
        return;
    }
    auto& row = samples[count];
    row.window = window;
    row.first = count++ & 1;
    row.blend = pixels.state.blend;
    row.brightness = pixels.state.brightness;
    row.flags = unsigned(pixels.state.has_windows) | (unsigned(pixels.state.has_obj_alpha) << 1)
              | (unsigned(pixels.state.blank) << 2) | (unsigned(pixels.state.window_cut != nullptr) << 3);
    auto candidate = pixels;
    candidate.state.has_geometry = false; // BG0 is transparent in the native base pass.
    row.start = svcGetSystemTick();
    if (row.first) original_base(candidate, comparison);
    else original_base(pixels, output);
    const auto middle = svcGetSystemTick();
    if (row.first) original_base(pixels, output);
    else original_base(candidate, comparison);
    const auto end = svcGetSystemTick();
    row.baseline = row.first ? end - middle : middle - row.start;
    row.candidate = row.first ? middle - row.start : end - middle;
    row.end_window = active_window.load();
    if (std::memcmp(&comparison, &output, sizeof(output)) != 0)
        for (int y=0; y<ntr::SCREEN_H; ++y) for (int x=0; x<ntr::SCREEN_W; ++x)
            row.mismatches += comparison.px[y][x] != output.px[y][x];
}

namespace base_cost {
bool save() {
    FILE* f = std::fopen(FT_OUTPUT "/base-cost.csv", "wb");
    if (!f) return false;
    bool ok = std::fputs("window,end_window,blend,brightness,flags,candidate_first,start_tick,baseline_ticks,candidate_ticks,mismatches\n", f) >= 0;
    bool matches = count != 0;
    for (unsigned i=0; i<count; ++i) {
        const auto& s = samples[i];
        matches &= s.mismatches == 0;
        if (std::fprintf(f,"%u,%u,%u,%u,%u,%u,%llu,%llu,%llu,%u\n",
            s.window,s.end_window,s.blend,s.brightness,s.flags,s.first,
            static_cast<unsigned long long>(s.start),static_cast<unsigned long long>(s.baseline),
            static_cast<unsigned long long>(s.candidate),s.mismatches) < 0) ok = false;
    }
    return std::fclose(f)==0 && ok && matches;
}
}
