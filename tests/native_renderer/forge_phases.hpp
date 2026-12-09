// Private Forge capture. Copy existing timestamps on the worker, serialize after shutdown.
#pragma once
#include "frame_timeline.hpp"
#include <cinttypes>

namespace sm64ds::forge {
struct Phases {
    // source_2d is inside update. Bridge and draw are worker wall times.
    // The nine adjacent stages are inside draw, including the frame-begin fence.
    std::uint64_t worker_start, source_2d, bridge, draw;
    // A whole game scope is credited when it ends, even if it started before
    // this job. Loads and evictions are cumulative successful operations.
    std::uint32_t completed_game, route, loads, evictions;
    std::array<std::uint32_t,9> stages;
    // BUILD163: native bottom-screen 2D (see FrameTiming).
    std::uint32_t native_2d_draws, fallback_2d, upload_2d_bytes;
    std::int32_t tone_2d;
#ifdef SM64DS_FORGE_PROFILE
    // BUILD164 Forge-Profile (SM64DS_FRESH_NATIVE_PROFILE=1): update_ticks =
    // logic + capture + skin + source_2d. capture and skin are the game
    // thread's model producer clocks credited to this job; logic is the rest
    // of the update (DS game code, sound commands, hooks). The capture stages
    // and render details nest inside capture and inside validate/preflight.
    // All zero when the profile clocks did not run (profiled 0).
    std::uint32_t profiled, logic, capture, skin, capture_models;
    std::array<std::uint32_t,5> capture_stages;
    std::array<std::uint32_t,4> render_detail;
    static std::uint32_t logic_of(const render::FrameTiming& r) noexcept {
        const std::uint64_t known = r.source_2d + r.producer;
        return r.profiled && r.update > known ? std::uint32_t(r.update - known) : 0;
    }
#endif

    explicit Phases(const render::FrameTiming& r) noexcept
        : worker_start(r.start), source_2d(r.source_2d), bridge(r.bridge), draw(r.draw),
          completed_game(r.game_overlap), route(r.route_2d), loads(r.loads),
          evictions(r.evictions), stages(r.stages), native_2d_draws(r.native_2d_draws),
          fallback_2d(r.fallback_2d), upload_2d_bytes(r.upload_2d_bytes), tone_2d(r.tone_2d)
#ifdef SM64DS_FORGE_PROFILE
        , profiled(r.profiled), logic(logic_of(r)),
          capture(r.profiled && r.producer > r.skin ? std::uint32_t(r.producer - r.skin) : 0),
          skin(r.profiled ? std::uint32_t(r.skin) : 0), capture_models(r.capture_models),
          capture_stages{r.capture[0], r.capture[1], r.capture[2], r.capture[3], r.capture[4]},
          render_detail(r.render_detail)
#endif
        {}
    Phases() = default;

    // Both suffixes include the leading comma and terminate the existing CSV row.
    static bool write_header(std::FILE* f) noexcept {
        return std::fputs(",worker_start_tick,source_2d_ticks,bridge_ticks,draw_ticks,game_completed_during_worker_ticks,"
            "route_2d,total_bank_loads,total_evictions,validate_ticks,begin_ticks,resources_ticks,dynamic_ticks,"
            "preflight_ticks,plan_ticks,geometry_ticks,compose_ticks,finish_ticks,"
            "native_2d_draws,fallback_2d,tone_2d,upload_2d_bytes"
#ifdef SM64DS_FORGE_PROFILE
            ",profiled,logic_ticks,capture_ticks,skin_ticks,capture_models,capture_materials_ticks,"
            "capture_poses_ticks,capture_normals_ticks,capture_lighting_ticks,capture_append_ticks,"
            "validate_lighting_ticks,preflight_models_ticks,preflight_2d_ticks,preflight_shadows_ticks"
#endif
            "\n", f) >= 0;
    }
    bool write(std::FILE* f) const noexcept {
        if (std::fprintf(f, ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64
                           ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32,
                         worker_start, source_2d, bridge, draw, completed_game, route, loads, evictions) < 0)
            return false;
        for (auto ticks : stages)
            if (std::fprintf(f, ",%" PRIu32, ticks) < 0) return false;
        if (std::fprintf(f, ",%" PRIu32 ",%" PRIu32 ",%" PRId32 ",%" PRIu32,
                         native_2d_draws, fallback_2d, tone_2d, upload_2d_bytes) < 0)
            return false;
#ifdef SM64DS_FORGE_PROFILE
        if (std::fprintf(f, ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32,
                         profiled, logic, capture, skin, capture_models) < 0)
            return false;
        for (auto ticks : capture_stages)
            if (std::fprintf(f, ",%" PRIu32, ticks) < 0) return false;
        for (auto ticks : render_detail)
            if (std::fprintf(f, ",%" PRIu32, ticks) < 0) return false;
#endif
        return std::fputc('\n', f) != EOF;
    }
};
}
