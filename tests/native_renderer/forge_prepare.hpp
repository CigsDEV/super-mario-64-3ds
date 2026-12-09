// Private single-level Forge capture. The game thread owns the samples until
// shutdown. Timings come from the existing seven boundaries in native present.
#pragma once
#include <array>
#include <cinttypes>

#ifdef SM64DS_FORGE_MAP_PROFILE
#include "forge_map_profile.hpp"
namespace forge_map { Snapshot latest{}; }
#endif

namespace prepare_capture {
struct Sample {
    std::uint64_t frame, scene, start;
    unsigned window;
    std::array<std::uint32_t, 7> ticks;
};
static std::array<Sample, 2048> samples;
static std::size_t used;
static bool incomplete;

#ifdef SM64DS_FORGE_MAP_PROFILE
struct MapRow {
    std::uint64_t frame;
    unsigned window;
    forge_map::Snapshot snapshot;
};
static std::array<MapRow, 2048> maps;
static std::size_t used_maps;

bool save_maps() {
    auto* f = std::fopen(FT_OUTPUT "/map.csv", "wb");
    if (!f) return false;
    bool ok = std::fputs("window,frame,sync_ticks,admission_ticks,background_ticks,objects_ticks,"
                         "raster_generation,overlay_generation,miss_address,sprites,text_layers,redrawn,full\n", f) >= 0;
    for (std::size_t i = 0; i < used_maps && ok; ++i) {
        const auto& r = maps[i];
        const auto& s = r.snapshot;
        ok = std::fprintf(f, "%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64
                          ",%" PRIu64 ",%" PRIu64 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 "\n",
                          r.window, r.frame, s.synced-s.start, s.admitted-s.synced, s.background-s.admitted,
                          s.finished-s.background, s.raster, s.overlay, s.miss, s.sprites, s.layers, s.redrawn, s.full) > 0;
    }
    return std::fclose(f) == 0 && ok;
}
#endif

bool save() {
#ifdef SM64DS_FORGE_MAP_PROFILE
    if (!save_maps()) return false;
#endif
    auto* file = std::fopen(FT_OUTPUT "/prepare.csv", "wb");
    if (!file) return false;
    bool ok = std::fputs("window,scene,frame,start_tick,wait_ticks,dialogue_ticks,seal_ticks,"
                         "engine_a_ticks,map_ticks,engine_b_ticks,sky_ticks\n", file) >= 0;
    for (std::size_t i = 0; i < used && ok; ++i) {
        const auto& row = samples[i];
        ok = std::fprintf(file, "%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64,
                          row.window, row.scene, row.frame, row.start) >= 0;
        for (auto ticks : row.ticks)
            if (std::fprintf(file, ",%" PRIu32, ticks) < 0) ok = false;
        if (std::fputc('\n', file) == EOF) ok = false;
    }
    return std::fclose(file) == 0 && ok && used && !incomplete;
}
}

extern "C" void sm64ds_forge_prepare(std::uint64_t frame, std::uint64_t scene,
                                     const std::uint64_t* boundaries) {
    using namespace prepare_capture;
    const unsigned window = active_window.load();
    if (!window) return;
    if (used == samples.size()) {
        incomplete = true;
        return;
    }
    auto& row = samples[used];
    row.frame = frame;
    row.scene = scene;
    row.start = boundaries[0];
    row.window = window;
    for (std::size_t i = 0; i < row.ticks.size(); ++i) {
        const auto elapsed = boundaries[i + 1] - boundaries[i];
        if (elapsed > UINT32_MAX) {
            incomplete = true;
            return;
        }
        row.ticks[i] = static_cast<std::uint32_t>(elapsed);
    }
#ifdef SM64DS_FORGE_MAP_PROFILE
    const auto& map = forge_map::latest;
    if (map.start && map.start >= boundaries[4] && map.finished <= boundaries[5])
        maps[used_maps++] = {frame, window, map};
#endif
    ++used;
}
