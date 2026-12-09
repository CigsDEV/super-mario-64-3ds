// Host check of the BUILD166 Forge-Profile actor clocks (forge_actor_profile.hpp).
// With an argument, also writes the synthetic run as actors-NN.csv there for
// test_forge_actor_profile.py (the analyzer side).
#include "forge_actor_profile.hpp"
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace ap = sm64ds::forge::actor_profile;

namespace {
struct Actor { std::uint32_t vptr, unique, param; std::uint16_t id; };
std::uint64_t t = 1000;

void scope(ap::Profiler& p, unsigned kind, unsigned id, std::uint64_t self, std::uint32_t vptr = 0) {
    p.enter(kind, id, vptr, t);
    t += self;
    p.exit(t);
}
// One game frame: input, the process manager walking Stage (3), Player (191)
// and two fish (147), the Player's ground query inside its Behavior, then the
// VBlank wait. Each step's own ticks are exact.
void frame(ap::Profiler& p, unsigned window, std::uint64_t fish) {
    p.frame(window, t);
    if (!p.armed()) { t += 5000; return; }
    scope(p, ap::phase, ap::frame_begin, 100);
    t += 40;  // untracked (frame start/HID, owned by another wrap)
    p.enter(ap::phase, ap::process_manager, 0, t); t += 10;
    scope(p, ap::behavior, 3, 2000, 0x0208c000);
    p.enter(ap::behavior, 191, 0x0210a844, t); t += 3000;
    scope(p, ap::collision_ground, 0, 700);  // charged to the Player's class, not to its Behavior
    t += 300;
    p.exit(t);
    scope(p, ap::behavior, 147, fish, 0x020a0008);
    scope(p, ap::behavior, 147, fish, 0x020a0008);
    t += 20;  // list walking: process_manager's own time
    scope(p, ap::render, 191, 900, 0x0210a844);
    p.exit(t);
    scope(p, ap::phase, ap::vblank_present, 50000);
}
std::vector<std::string> lines(const ap::Profiler& p, unsigned base) {
    std::FILE* f = std::tmpfile();
    assert(f && ap::Profiler::write_header(f) && p.write(f, base));
    std::rewind(f);
    std::vector<std::string> out;
    char line[512];
    while (std::fgets(line, sizeof line, f)) out.emplace_back(line);
    std::fclose(f);
    return out;
}
const std::string* find(const std::vector<std::string>& rows, const std::string& prefix) {
    for (const auto& row : rows)
        if (row.compare(0, prefix.size(), prefix) == 0) return &row;
    return nullptr;
}
}

int main(int argc, char** argv) {
    static_assert(ap::us_ticks(1000) == 268111, "1 ms of the ARM11 system tick");
    assert(ap::bucket(0) == 0 && ap::bucket(ap::us_ticks(10) - 1) == 0 && ap::bucket(ap::us_ticks(10)) == 1);
    assert(ap::bucket(ap::us_ticks(4000)) == ap::kBuckets - 1 && ap::bucket(~0u) == ap::kBuckets - 1);

    auto owned = std::make_unique<ap::Profiler>();
    auto& p = *owned;
    p.set_tick_cost(120);
    frame(p, 0, 0);        // outside any window: nothing armed, nothing kept
    assert(!p.armed());
    frame(p, 3, 1000);     // window 3: three frames, the fish get heavier
    frame(p, 3, 1000);
    frame(p, 3, 400000);   // 1.49 ms per fish in this frame
    frame(p, 0, 0);        // window closes
    assert(!p.armed() && p.windows() == 1 && p.depth() == 0);
    frame(p, 5, 500);      // window 5 stays open until shutdown
    frame(p, 5, 500);
    p.finish();            // folds the last frame up to its last event
    assert(p.windows() == 2);

    const auto rows = lines(p, 40);
    assert(rows[0] == "window,kind,id,name,vptr,frames,calls,sum_ticks,max_ticks,h_lt10us,h_lt25us,h_lt50us,"
                      "h_lt100us,h_lt200us,h_lt400us,h_lt700us,h_lt1000us,h_lt1500us,h_lt2500us,h_lt4000us,h_ge4000us\n");
    // Window rows: 3 folded frames; per frame 2 x 9 scopes + 1 boundary clock reads.
    const auto* w3 = find(rows, "43,window,");
    assert(w3);
    unsigned long long frames, events, wall, cost;
    assert(std::sscanf(w3->c_str(), "43,window,0,,0x0,%llu,%llu,%llu,%llu", &frames, &events, &wall, &cost) == 4);
    assert(frames == 3 && events == 3 * 19 && cost == 120);
    assert(find(rows, "45,window,0,,0x0,2,"));
    assert(!find(rows, "43,dropped") && !find(rows, "45,dropped"));
    // Exclusive Behavior: the Player's own 3300 ticks, its ground query apart.
    assert(find(rows, "43,behavior,191,,0x0210a844,3,3,9900,3300,0,3,0,0,0,0,0,0,0,0,0,0\n"));
    assert(find(rows, "43,collision_ground,191,,0x0210a844,3,3,2100,700,3,0,0,0,0,0,0,0,0,0,0,0\n"));
    // Two fish per frame sum per frame: 2000, 2000 and 800000 ticks (2.98 ms).
    assert(find(rows, "43,behavior,147,,0x020a0008,3,6,804000,800000,2,0,0,0,0,0,0,0,0,0,1,0\n"));
    assert(find(rows, "43,phase,4,process_manager,0x00000000,3,3,90,30,3,0,0,0,0,0,0,0,0,0,0,0\n"));
    assert(find(rows, "43,phase,10,untracked,0x00000000,3,0,120,40,3,0,0,0,0,0,0,0,0,0,0,0\n"));
    assert(find(rows, "43,phase,7,vblank_present_1a4bc,"));
    // attributed = everything but vblank_present, whole frames: 100+40+30+2000+3300+700+2*fish+900.
    const std::uint64_t base = 100 + 40 + 30 + 2000 + 3300 + 700 + 900;
    char expected[160];
    std::snprintf(expected, sizeof expected, "43,phase,11,attributed,0x00000000,3,0,%llu,%llu,",
                  (unsigned long long)(3 * base + 2 * (1000 + 1000 + 400000)), (unsigned long long)(base + 800000));
    assert(find(rows, expected));
    assert(wall == 3 * (base + 2 * 0 + 50000) + 2 * 2000 + 800000);
    // Window 5: both frames, the second folded by finish().
    assert(find(rows, "45,behavior,147,,0x020a0008,2,4,2000,1000,"));

    // A window with more classes than kTop keeps the top ones and one
    // remainder per kind; the stack overflow is counted, never corrupting.
    auto other = std::make_unique<ap::Profiler>();
    auto& q = *other;
    q.frame(1, t);
    for (unsigned id = 0; id < 30; ++id) scope(q, ap::behavior, 100 + id, 1000 + id);
    for (unsigned d = 0; d < ap::kDepth + 2; ++d) q.enter(ap::behavior, 600, 0, t++);  // id 600 -> class 511
    for (unsigned d = 0; d < ap::kDepth + 2; ++d) q.exit(t++);
    assert(q.depth() == 0);
    q.frame(0, t);
    const auto many = lines(q, 0);
    unsigned kept = 0;
    for (const auto& row : many) kept += row.compare(0, 11, "1,behavior,") == 0;
    assert(kept == ap::kTop + 1);
    assert(find(many, "1,behavior,129,,"));            // the heaviest class
    assert(!find(many, "1,behavior,100,,"));           // the lightest went to the remainder
    assert(find(many, "1,behavior,1023,(other),"));
    assert(find(many, "1,dropped,0,,0x0,0,2,0,0,"));    // two scopes past the 16-deep stack

    if (argc > 1) {
        // The analyzer fixture: level 8, harness base 0.
        const std::string path = std::string(argv[1]) + "/actors-08.csv";
        std::FILE* f = std::fopen(path.c_str(), "wb");
        assert(f && ap::Profiler::write_header(f) && p.write(f, 0) && std::fclose(f) == 0);
    }
    std::puts("forge actor profile ok");
}
