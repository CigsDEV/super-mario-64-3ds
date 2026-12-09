// BUILD166 Forge-Profile: exclusive CPU time of the DS game update per actor
// class and per engine phase. Portable (host-tested); the console side is
// forge_actor_profile_3ds.cpp, which feeds it svcGetSystemTick values from
// link-time wraps of the game's process dispatch.
//
// Model. Every instrumented scope (an actor's Process call, a collision
// query, a frame phase) is an enter/exit pair, each reading the clock once.
// The time between two consecutive events goes to the scope on top of the
// stack, so nested scopes are exclusive: a parent's Behavior does not include
// the collision queries or the spawned child's init it triggers. Time with an
// empty stack inside a frame goes to the "untracked" phase (the parts of the
// main loop that other wraps own: frame start/HID, scene spawn, IRQ ack).
//
// Nothing is written while the game runs. Each frame folds its per-key ticks
// into the open report window (sum, max, a per-frame histogram); a window that
// ends keeps its top classes and per-kind remainders in a fixed RAM array; the
// harness writes them after shutdown, next to level-NN.csv.
#pragma once
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace sm64ds::forge::actor_profile {

constexpr std::uint32_t kTickHz = 268111856u;  // SYSCLOCK_ARM11

enum Kind : std::uint8_t {
    behavior, render, init, cleanup,                                   // fBase_c::Process passes
    collision_ground, collision_line, collision_sphere,                // dBgCh_*::DetectClsn
    particles_update, particles_render,                                // Particle::SysTracker::Update, Particle::RenderAll
    phase,                                                             // engine phases (id = Phase)
    kinds
};
inline constexpr const char* kKindNames[kinds] = {
    "behavior", "render", "init", "cleanup", "collision_ground", "collision_line", "collision_sphere",
    "particles_update", "particles_render", "phase"};
// Sub-scopes (collision, particles) are keyed by the class of the enclosing
// actor scope, or kNoActor outside any actor.
constexpr bool is_sub(unsigned kind) { return kind >= collision_ground && kind < phase; }

// fBase_c::actorID (u16 at +0x0c). Larger ids share the last class.
constexpr unsigned kClasses = 512, kNoActor = 510, kClassOverflow = 511;
// The id column of a kind's remainder (classes outside the window's top N).
constexpr unsigned kOther = 1023;

enum Phase : std::uint16_t {
    frame_begin, touch, keys, input_reset, process_manager, scene_tree, scene_object,
    vblank_present, sound, post_frame, untracked, attributed, phases
};
// func_020197b8's main loop, in order. process_manager and scene_tree are the
// list walks themselves (func_02044120, func_020441cc) without the actors.
// vblank_present waits for the DS VBlank and runs the native present (2D
// preparation, job hand-off): never game logic. attributed is synthetic: the
// per-frame sum of every key except vblank_present (its p99 is a whole-frame
// p99, unlike the per-key sums).
inline constexpr const char* kPhaseNames[phases] = {
    "frame_begin_19ac4", "touch_bb60", "keys_bc7c", "input_reset_23498", "process_manager",
    "scene_tree_pass", "scene_object_19404", "vblank_present_1a4bc", "sound_1ffcc", "post_frame_132d8",
    "untracked", "attributed"};

// Per-frame histogram of a key's summed ticks: bucket i counts frames below
// kEdgesUs[i] (and at or above the previous edge); the last is the rest.
constexpr unsigned kBuckets = 12;
inline constexpr std::uint32_t kEdgesUs[kBuckets - 1] = {10, 25, 50, 100, 200, 400, 700, 1000, 1500, 2500, 4000};
constexpr std::uint32_t us_ticks(std::uint32_t us) { return std::uint32_t(std::uint64_t(us) * kTickHz / 1000000u); }
inline unsigned bucket(std::uint32_t ticks) {
    unsigned i = 0;
    while (i < kBuckets - 1 && ticks >= us_ticks(kEdgesUs[i])) ++i;
    return i;
}

constexpr unsigned kTop = 20;          // actor keys kept per window (all kinds but phase)
constexpr unsigned kSlots = 384;       // distinct keys alive in one window
constexpr unsigned kDepth = 16;
constexpr unsigned kMaxRecords = 1600; // ~90 KB of BSS
constexpr unsigned kMaxWindows = 64;

struct Record {
    std::uint16_t window, id;
    std::uint8_t kind;
    std::uint32_t vptr, frames, calls, max_ticks;
    std::uint64_t sum_ticks;
    std::uint16_t hist[kBuckets];
};
struct WindowInfo {
    std::uint16_t window;
    std::uint32_t frames, events, stack_overflow, slot_overflow, records_dropped;
    std::uint64_t wall_ticks;
};

class Profiler {
public:
    Profiler() { std::memset(slot_of_, 0xff, sizeof slot_of_); }

    // Hot path. Callers check armed() first; nothing is recorded otherwise.
    bool armed() const { return armed_; }
    unsigned depth() const { return depth_; }

    void enter(unsigned kind, unsigned id, std::uint32_t vptr, std::uint64_t now) {
        ++events_;
        charge(now);
        if (depth_ == kDepth) { ++overflow_depth_; ++lost_; return; }
        if (is_sub(kind)) id = depth_ ? stack_[depth_ - 1].actor : kNoActor;
        else if (kind != phase && id >= kClasses) id = kClassOverflow;
        const auto slot = slot_for(kind * kClasses + id);
        if (slot != kNone) { ++slots_[slot].calls; if (kind < phase && vptr) vptr_[id] = vptr; }
        const std::uint16_t actor = kind < collision_ground ? std::uint16_t(id) :
                                    depth_ ? stack_[depth_ - 1].actor : std::uint16_t(kNoActor);
        stack_[depth_++] = {slot, actor};
    }
    void exit(std::uint64_t now) {
        ++events_;
        if (lost_) { --lost_; charge(now); return; }  // the overflowed scope's time stays with its parent
        charge(now);
        if (depth_) --depth_;
    }

    // Frame boundary (depth 0, the top of the game's main loop): fold the
    // frame that ends here into its window, then arm for `window` (0 = none).
    void frame(unsigned window, std::uint64_t now) {
        if (depth_) return;
        if (armed_) {
            ++events_;
            charge(now);
            fold(now - frame_start_);
        }
        if (window != window_) close();
        window_ = window;
        armed_ = window != 0;
        frame_start_ = last_ = now;
    }
    // Stop recording (shutdown, after the game loop returned): the last frame
    // is folded up to its last event; the shutdown itself is never charged.
    void finish() {
        if (armed_) fold(last_ - frame_start_);
        close();
        armed_ = false; window_ = 0; depth_ = 0; lost_ = 0;
    }
    void set_tick_cost(std::uint32_t ticks) { tick_cost_ = ticks; }

    unsigned records() const { return records_; }
    const Record& record(unsigned i) const { return record_[i]; }
    unsigned windows() const { return windows_; }
    const WindowInfo& window_info(unsigned i) const { return window_info_[i]; }
    std::uint32_t tick_cost() const { return tick_cost_; }

    // CSV: one row per kept key per window, plus one "window" row per window
    // (frames, events = clock reads, sum = wall ticks of the folded frames,
    // max = clock cost per read) and a "dropped" row when anything was lost
    // (calls = stack overflows, frames = window slot overflows, sum = records
    // that did not fit). `base` matches the harness's window numbering.
    static bool write_header(std::FILE* f) {
        if (std::fputs("window,kind,id,name,vptr,frames,calls,sum_ticks,max_ticks", f) < 0) return false;
        for (unsigned i = 0; i < kBuckets - 1; ++i)
            if (std::fprintf(f, ",h_lt%" PRIu32 "us", kEdgesUs[i]) < 0) return false;
        return std::fprintf(f, ",h_ge%" PRIu32 "us\n", kEdgesUs[kBuckets - 2]) >= 0;
    }
    bool write(std::FILE* f, unsigned base) const {
        for (unsigned w = 0; w < windows_; ++w) {
            const auto& info = window_info_[w];
            if (std::fprintf(f, "%u,window,0,,0x0,%" PRIu32 ",%" PRIu32 ",%" PRIu64 ",%" PRIu32,
                             base + info.window, info.frames, info.events, info.wall_ticks, tick_cost_) < 0 ||
                !zeros(f))
                return false;
            if ((info.stack_overflow || info.slot_overflow || info.records_dropped) &&
                (std::fprintf(f, "%u,dropped,0,,0x0,%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",0",
                              base + info.window, info.slot_overflow, info.stack_overflow, info.records_dropped) < 0 ||
                 !zeros(f)))
                return false;
        }
        for (unsigned i = 0; i < records_; ++i) {
            const auto& r = record_[i];
            const char* name = r.kind == phase && r.id < phases ? kPhaseNames[r.id] : r.id == kOther ? "(other)" : "";
            if (std::fprintf(f, "%u,%s,%u,%s,0x%08" PRIx32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu64 ",%" PRIu32,
                             base + r.window, kKindNames[r.kind], unsigned(r.id), name, r.vptr, r.frames, r.calls,
                             r.sum_ticks, r.max_ticks) < 0)
                return false;
            for (auto h : r.hist)
                if (std::fprintf(f, ",%u", unsigned(h)) < 0) return false;
            if (std::fputc('\n', f) == EOF) return false;
        }
        return true;
    }

private:
    static constexpr std::uint16_t kNone = 0xffff;
    struct Slot {
        std::uint64_t sum;
        std::uint32_t frame_ticks, max, calls, frames, serial;
        std::uint16_t key, hist[kBuckets];
    };
    struct Entry { std::uint16_t slot, actor; };

    static bool zeros(std::FILE* f) {
        for (unsigned i = 0; i < kBuckets; ++i)
            if (std::fputs(",0", f) < 0) return false;
        return std::fputc('\n', f) != EOF;
    }
    std::uint16_t slot_for(unsigned key) {
        auto slot = slot_of_[key];
        if (slot != kNone) return slot;
        if (used_ == kSlots) { ++overflow_slots_; return kNone; }
        slot = std::uint16_t(used_++);
        slots_[slot] = Slot{};
        slots_[slot].key = std::uint16_t(key);
        slots_[slot].serial = ~0u;
        slot_of_[key] = slot;
        return slot;
    }
    void add(std::uint16_t slot, std::uint32_t ticks) {
        if (slot == kNone) return;
        auto& s = slots_[slot];
        if (s.serial != serial_) { s.serial = serial_; if (touched_ < kSlots) touch_[touched_++] = slot; }
        s.frame_ticks += ticks;
    }
    // The time since the previous event belongs to the top scope.
    void charge(std::uint64_t now) {
        if (!armed_) { last_ = now; return; }
        const auto d = std::uint32_t(now - last_);
        last_ = now;
        add(depth_ ? stack_[depth_ - 1].slot : slot_for(phase * kClasses + untracked), d);
    }
    void fold(std::uint64_t wall) {
        std::uint64_t total = 0;
        const unsigned skip = phase * kClasses + vblank_present;
        for (unsigned i = 0; i < touched_; ++i)
            if (slots_[touch_[i]].key != skip) total += slots_[touch_[i]].frame_ticks;
        add(slot_for(phase * kClasses + attributed), std::uint32_t(total));
        for (unsigned i = 0; i < touched_; ++i) {
            auto& s = slots_[touch_[i]];
            const auto v = s.frame_ticks;
            s.frame_ticks = 0;
            s.sum += v;
            ++s.frames;
            if (v > s.max) s.max = v;
            ++s.hist[bucket(v)];
        }
        touched_ = 0;
        ++serial_;
        ++frames_;
        wall_ += wall;
    }
    void keep(const Slot& s, bool other) {
        if (records_ == kMaxRecords) { ++dropped_records_; return; }
        auto& r = record_[records_++];
        r = Record{};
        r.window = std::uint16_t(window_);
        r.kind = std::uint8_t(s.key / kClasses);
        r.id = other ? std::uint16_t(kOther) : std::uint16_t(s.key % kClasses);
        r.vptr = other || r.kind == phase ? 0 : vptr_[r.id];
        r.frames = s.frames; r.calls = s.calls; r.max_ticks = s.max; r.sum_ticks = s.sum;
        if (!other) std::memcpy(r.hist, s.hist, sizeof r.hist);
    }
    void close() {
        if (window_ && frames_) {
            // Phases always; the top kTop other keys by sum; one remainder per kind.
            bool kept[kSlots]{};
            for (unsigned i = 0; i < used_; ++i)
                if (slots_[i].key / kClasses == phase) { keep(slots_[i], false); kept[i] = true; }
            for (unsigned n = 0; n < kTop; ++n) {
                unsigned best = kSlots;
                for (unsigned i = 0; i < used_; ++i)
                    if (!kept[i] && slots_[i].frames && (best == kSlots || slots_[i].sum > slots_[best].sum)) best = i;
                if (best == kSlots) break;
                keep(slots_[best], false);
                kept[best] = true;
            }
            Slot rest[phase]{};
            for (unsigned i = 0; i < used_; ++i)
                if (!kept[i] && slots_[i].frames) {
                    auto& o = rest[slots_[i].key / kClasses];
                    o.key = std::uint16_t(slots_[i].key / kClasses * kClasses);
                    o.sum += slots_[i].sum; o.calls += slots_[i].calls;
                    if (slots_[i].max > o.max) o.max = slots_[i].max;
                    if (slots_[i].frames > o.frames) o.frames = slots_[i].frames;
                }
            for (const auto& o : rest)
                if (o.sum || o.calls) keep(o, true);
            if (windows_ < kMaxWindows)
                window_info_[windows_++] = {std::uint16_t(window_), frames_, events_, overflow_depth_, overflow_slots_,
                                            dropped_records_, wall_};
        }
        for (unsigned i = 0; i < used_; ++i) slot_of_[slots_[i].key] = kNone;
        used_ = touched_ = 0;
        frames_ = events_ = overflow_depth_ = overflow_slots_ = dropped_records_ = 0;
        wall_ = 0;
    }

    bool armed_ = false;
    unsigned window_ = 0, depth_ = 0, lost_ = 0, used_ = 0, touched_ = 0;
    std::uint32_t serial_ = 0, frames_ = 0, events_ = 0, tick_cost_ = 0;
    std::uint32_t overflow_depth_ = 0, overflow_slots_ = 0, dropped_records_ = 0;
    std::uint64_t last_ = 0, frame_start_ = 0, wall_ = 0;
    Entry stack_[kDepth]{};
    std::uint16_t slot_of_[kinds * kClasses];
    std::uint16_t touch_[kSlots]{};
    std::uint32_t vptr_[kClasses]{};
    Slot slots_[kSlots]{};
    Record record_[kMaxRecords]{};
    WindowInfo window_info_[kMaxWindows]{};
    unsigned records_ = 0, windows_ = 0;
};

}  // namespace sm64ds::forge::actor_profile
