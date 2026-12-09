// BUILD166 Forge-Profile only (build_numbered_gameplay.py forge-profile).
// Link-time wraps of the DS game's main loop and process dispatch, feeding
// forge_actor_profile.hpp. Never linked into the Tour or Manual builds.
//
// Dispatch: func_020197b8 (the game's main loop) calls func_02044120 (the
// process manager) once per frame; it walks the lists with func_02043fdc and
// func_020441cc, whose per-node callbacks (unmatched/actor_process_tables.cpp)
// call these four fBase_c::Process wrappers: func_0204335c init,
// func_02043288 behavior (Before/Behavior/AfterBehavior), func_0204322c
// render, func_020432e4 cleanup. Every wrapped call comes from another object
// file, so --wrap reaches all of them. All of it runs on the one cooperative
// game task (port/hal/thread_wait.cpp), so the profiler is not locked.
#include <3ds.h>
#include "port.h"
#include "forge_actor_profile.hpp"

namespace ap = sm64ds::forge::actor_profile;

// Harness (forge_gameplay.cpp, SM64DS_FORGE_ACTOR_PROFILE): the open report
// window, 0 between windows.
extern "C" unsigned sm64ds_forge_active_window();

namespace {
ap::Profiler profiler;
bool calibrated = false;

inline std::uint64_t now() { return svcGetSystemTick(); }

// The clock is an SVC: its own cost is reported so the analysis can state
// the profile's overhead per frame (events x cost).
std::uint32_t calibrate() {
    constexpr unsigned n = 64;
    const auto start = now();
    std::uint64_t end = start;
    for (unsigned i = 0; i < n; ++i) end = now();
    return std::uint32_t((end - start + n / 2) / n);
}

struct Scope {
    bool on;
    Scope(unsigned kind, unsigned id) : on(profiler.armed()) { if (on) profiler.enter(kind, id, 0, now()); }
    ~Scope() { if (on) profiler.exit(now()); }
};
struct ActorScope {
    bool on;
    ActorScope(unsigned kind, const void* self) : on(profiler.armed() && self) {
        if (!on) return;
        const auto* p = static_cast<const unsigned char*>(self);
        const auto id = *reinterpret_cast<const std::uint16_t*>(p + 0x0c);  // fBase_c::actorID
        const auto vptr = *reinterpret_cast<const std::uint32_t*>(p);
        profiler.enter(kind, id, vptr, now());  // never read self after the call: cleanup frees it
    }
    ~ActorScope() { if (on) profiler.exit(now()); }
};
}

extern "C" {
void __real_func_02019ac4();
void __real_func_0203bb60();
void __real_func_0203bc7c();
void __real_func_02023498();
void __real_func_02044120();
void* __real_func_020441cc(void*);
void __real_func_02019404();
void __real_func_0201a4bc();
void __real_func_0201ffcc();
void __real_func_020132d8();
int __real_func_0204335c(void*);
int __real_func_02043288(void*);
int __real_func_0204322c(void*);
int __real_func_020432e4(void*);
int __real__ZN9dBgCh_Gnd10DetectClsnEv(void*);
bool __real__ZN9dBgCh_Lin10DetectClsnEv(void*);
int __real__ZN12dBgCh_SphCrr10DetectClsnEv(void*);
void __real__ZN8Particle10SysTracker6UpdateEv(void*);
void __real__ZN8Particle9RenderAllEv();

// The top of every main-loop iteration: the frame boundary.
void __wrap_func_02019ac4() {
    if (!profiler.depth()) {
        if (!calibrated) { profiler.set_tick_cost(calibrate()); calibrated = true; }
        profiler.frame(sm64ds_forge_active_window(), now());
    }
    Scope s(ap::phase, ap::frame_begin);
    __real_func_02019ac4();
}
void __wrap_func_0203bb60() { Scope s(ap::phase, ap::touch); __real_func_0203bb60(); }
void __wrap_func_0203bc7c() { Scope s(ap::phase, ap::keys); __real_func_0203bc7c(); }
void __wrap_func_02023498() { Scope s(ap::phase, ap::input_reset); __real_func_02023498(); }
void __wrap_func_02044120() { Scope s(ap::phase, ap::process_manager); __real_func_02044120(); }
void* __wrap_func_020441cc(void* list) { Scope s(ap::phase, ap::scene_tree); return __real_func_020441cc(list); }
void __wrap_func_02019404() { Scope s(ap::phase, ap::scene_object); __real_func_02019404(); }
void __wrap_func_0201a4bc() { Scope s(ap::phase, ap::vblank_present); __real_func_0201a4bc(); }
void __wrap_func_0201ffcc() { Scope s(ap::phase, ap::sound); __real_func_0201ffcc(); }
void __wrap_func_020132d8() { Scope s(ap::phase, ap::post_frame); __real_func_020132d8(); }

int __wrap_func_0204335c(void* self) { ActorScope s(ap::init, self); return __real_func_0204335c(self); }
int __wrap_func_02043288(void* self) { ActorScope s(ap::behavior, self); return __real_func_02043288(self); }
int __wrap_func_0204322c(void* self) { ActorScope s(ap::render, self); return __real_func_0204322c(self); }
int __wrap_func_020432e4(void* self) { ActorScope s(ap::cleanup, self); return __real_func_020432e4(self); }

int __wrap__ZN9dBgCh_Gnd10DetectClsnEv(void* self) {
    Scope s(ap::collision_ground, 0); return __real__ZN9dBgCh_Gnd10DetectClsnEv(self);
}
bool __wrap__ZN9dBgCh_Lin10DetectClsnEv(void* self) {
    Scope s(ap::collision_line, 0); return __real__ZN9dBgCh_Lin10DetectClsnEv(self);
}
int __wrap__ZN12dBgCh_SphCrr10DetectClsnEv(void* self) {
    Scope s(ap::collision_sphere, 0); return __real__ZN12dBgCh_SphCrr10DetectClsnEv(self);
}
void __wrap__ZN8Particle10SysTracker6UpdateEv(void* self) {
    Scope s(ap::particles_update, 0); __real__ZN8Particle10SysTracker6UpdateEv(self);
}
void __wrap__ZN8Particle9RenderAllEv() { Scope s(ap::particles_render, 0); __real__ZN8Particle9RenderAllEv(); }

// After shutdown, from the harness's write_evidence: actors-NN.csv beside
// level-NN.csv, appended by a re-entry boot like the level CSV.
int sm64ds_forge_actor_profile_write(int level, unsigned base, int append) {
    profiler.finish();
    char path[96];
    std::snprintf(path, sizeof path, FT_OUTPUT "/actors-%02d.csv", level);
    std::FILE* f = std::fopen(path, append ? "ab" : "wb");
    if (!f) return 0;
    static char buffer[16384];
    std::setvbuf(f, buffer, _IOFBF, sizeof buffer);
    bool ok = (append || ap::Profiler::write_header(f)) && profiler.write(f, base);
    return std::fclose(f) == 0 && ok;
}
}
