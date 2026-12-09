#include "forge_phases.hpp"
#include <cassert>
#include <string>

int main() {
    sm64ds::render::FrameTiming r;
    r.start = 8295178726ULL;
    r.source_2d = 428; r.bridge = 17; r.draw = 4500;
    r.game_overlap = 1400; r.route_2d = 22; r.loads = 42; r.evictions = 8;
    r.stages = {9,44,4281,71,6,43,13,12,20};
    r.native_2d_draws = 7; r.fallback_2d = 0x80000010u; r.tone_2d = -7; r.upload_2d_bytes = 24576;
    // BUILD164 profile split: update 9000 = logic 5100 + capture 2700 + skin 800 + 2D 428 (+ rounding).
    r.update = 9000; r.producer = 3500; r.skin = 800; r.profiled = true; r.capture_models = 31;
    r.capture = {900, 700, 300, 600, 200, 800}; r.render_detail = {120, 900, 1500, 60};
    const sm64ds::forge::Phases saved(r);
    r = {}; // The worker's job and metrics can be reused before the post-run export.
    auto* f = std::tmpfile();
    assert(f);
    assert(sm64ds::forge::Phases::write_header(f));
    assert(saved.write(f));
    std::rewind(f);
    char line[1024];
    assert(std::fgets(line, sizeof line, f));
    assert(std::string(line) == ",worker_start_tick,source_2d_ticks,bridge_ticks,draw_ticks,game_completed_during_worker_ticks,"
        "route_2d,total_bank_loads,total_evictions,validate_ticks,begin_ticks,resources_ticks,dynamic_ticks,"
        "preflight_ticks,plan_ticks,geometry_ticks,compose_ticks,finish_ticks,"
        "native_2d_draws,fallback_2d,tone_2d,upload_2d_bytes"
#ifdef SM64DS_FORGE_PROFILE
        ",profiled,logic_ticks,capture_ticks,skin_ticks,capture_models,capture_materials_ticks,"
        "capture_poses_ticks,capture_normals_ticks,capture_lighting_ticks,capture_append_ticks,"
        "validate_lighting_ticks,preflight_models_ticks,preflight_2d_ticks,preflight_shadows_ticks"
#endif
        "\n");
    assert(std::fgets(line, sizeof line, f));
    assert(std::string(line) == ",8295178726,428,17,4500,1400,22,42,8,9,44,4281,71,6,43,13,12,20,7,2147483664,-7,24576"
#ifdef SM64DS_FORGE_PROFILE
        ",1,5072,2700,800,31,900,700,300,600,200,120,900,1500,60"
#endif
        "\n");
    assert(std::fgetc(f) == EOF && !std::ferror(f));
    assert(std::fclose(f) == 0);
#ifdef SM64DS_FORGE_PROFILE
    // Without the game-thread clocks the split stays empty: never a logic
    // share computed from a producer that was not measured.
    sm64ds::render::FrameTiming unprofiled;
    unprofiled.update = 9000; unprofiled.source_2d = 428;
    const sm64ds::forge::Phases off(unprofiled);
    assert(!off.profiled && !off.logic && !off.capture && !off.skin);
    // A producer credited from earlier skipped updates can exceed this update.
    r.update = 1000;
    assert(!sm64ds::forge::Phases(r).logic);
#endif
}
