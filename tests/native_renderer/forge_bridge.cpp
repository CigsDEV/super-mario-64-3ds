// beta-02 compose_bridge foreground component. The fixture uses DS-sized
// planes and independently specified pixel answers for each priority/effect case.
#include "../../source/integrated_native/renderer/bridge_composition.hpp"
#include <cstdio>
#include <cinttypes>
#ifdef __3DS__
#include <3ds.h>
#include "port.h"
#endif

namespace {
using sm64ds::render::bridge_policy::ForegroundPlanes;
using sm64ds::render::bridge_policy::compose_foreground;
constexpr unsigned width = 256, height = 192, pixels = width * height;
struct Tile { uint8_t layer, priority, back, back_priority, window, alpha; };
constexpr Tile tiles[] = {
    {3,1,5,4,63,0},       // BG tie: geometry wins
    {4,1,5,4,63,0},       // OBJ tie: OBJ wins
    {0x84,1,3,1,31,4},    // semi OBJ above tied BG, effects masked
    {0x84,0,4,0,63,8},    // second OBJ sits between front and geometry
    {2,3,5,4,62,0},       // window hides geometry
    {0x84,1,5,4,63,16},   // own alpha upper endpoint
    {0x84,1,5,4,63,17},   // register alpha sentinel
    {4,0,5,4,31,0},       // effects masked for regular OBJ
    {0x84,1,5,4,63,0},    // own alpha lower endpoint
    {3,1,5,4,31,0},       // geometry visible, brightness masked
    {2,0,4,1,63,0},       // back OBJ wins geometry tie
    {0x84,1,5,4,62,8},    // semi OBJ in a geometry-disabled window
};
enum Answer { clear, resolved, a0, a4, a6, a8, a16, dark, light };
struct Case {
    const char* name;
    bool windows, obj;
    unsigned blend, alpha, brightness;
    Answer answers[sizeof(tiles)/sizeof(*tiles)];
};
// Each row is a golden overlay for the twelve tiles above. Alpha values
// below are literal ARGB bytes, independent of the renderer's classifier.
constexpr Case cases[] = {
    {"priority",false,false,0,0,0,
     {clear,resolved,resolved,resolved,clear,resolved,resolved,resolved,resolved,clear,resolved,resolved}},
    {"window-dark",true,false,0xc1,0,8,
     {dark,resolved,resolved,resolved,resolved,resolved,resolved,resolved,resolved,clear,resolved,resolved}},
    {"window-light",true,false,0x81,0,7,
     {light,resolved,resolved,resolved,resolved,resolved,resolved,resolved,resolved,clear,resolved,resolved}},
    {"obj-alpha",false,true,0x150,0x0a06,0,
     {clear,a6,a4,resolved,clear,a16,a6,a6,a0,clear,resolved,a8}},
    {"window-obj",true,true,0x150,0x0a06,0,
     {clear,a6,a4,resolved,resolved,a16,a6,resolved,a0,clear,resolved,resolved}},
    {"unequal-sum",true,true,0x150,0x0806,0,
     {clear,resolved,a4,resolved,resolved,a16,resolved,resolved,a0,clear,resolved,resolved}},
};
constexpr uint32_t alphas[] = {0x00000000,0x40000000,0x60000000,0x80000000,0xff000000};
static uint32_t front[pixels], back[pixels], actual[pixels], expected[pixels];
static uint8_t layer[pixels], priority[pixels], back_layer[pixels], back_priority[pixels],
               window[pixels], alpha[pixels];

void prepare(const Case& c) {
    for (unsigned i=0; i<pixels; ++i) {
        const unsigned tile=((i%width)/8 + (i/width)/8) % (sizeof(tiles)/sizeof(*tiles));
        const Tile t=tiles[tile];
        layer[i]=t.layer; priority[i]=t.priority;
        back_layer[i]=t.back; back_priority[i]=t.back_priority;
        window[i]=t.window; alpha[i]=t.alpha;
        front[i]=0x56000000u | ((i*0x15347u)&0xffffff);
        back[i]=0x12000000u | ((i*0x10721u+123)&0xffffff);
        const Answer answer=c.answers[tile];
        switch (answer) {
        case clear: expected[i]=0; break;
        case resolved: expected[i]=back[i]|0xff000000u; break;
        case dark: expected[i]=0x80000000u; break;
        case light: expected[i]=0x70ffffffu; break;
        default: expected[i]=alphas[answer-a0]|(front[i]&0xffffffu); break;
        }
    }
}

uint64_t ticks() {
#ifdef __3DS__
    return svcGetSystemTick();
#else
    return 0; // Host checks only pixel equality.
#endif
}

bool run(FILE* f, unsigned repeats, const char* model, unsigned frequency) {
    if (std::fprintf(f,"case,pass,model,ticks,ticks_per_second,pixels,mismatches,first_index,expected_argb,actual_argb\n")<0)
        return false;
    for (const auto& c: cases) {
        prepare(c);
        const ForegroundPlanes planes{front,back,layer,priority,back_layer,back_priority,
                                      c.windows?window:nullptr,c.obj?alpha:nullptr};
        for (unsigned pass=1; pass<=repeats; ++pass) {
#ifdef __3DS__
            if (!aptMainLoop()) return false;
#endif
            const auto start=ticks();
            const bool any=compose_foreground(planes,actual,pixels,1,c.blend,c.alpha,c.brightness);
            const auto elapsed=ticks()-start;
            unsigned mismatches=0, first=0;
            for (unsigned i=0; i<pixels; ++i) {
                if (actual[i]!=expected[i]) {
                    if (!mismatches) first=i;
                    ++mismatches;
                }
            }
            if (std::fprintf(f,"%s,%u,%s,%" PRIu64 ",%u,%u,%u,%d,%08" PRIx32 ",%08" PRIx32 "\n",
                c.name,pass,model,elapsed,frequency,pixels,mismatches,mismatches?int(first):-1,
                mismatches?expected[first]:0u,mismatches?actual[first]:0u)<0 || mismatches || !any)
                return false;
        }
    }
    return true;
}
}

int main() {
#ifdef __3DS__
    if (!ft_begin()) return 1;
    bool is_new=false;
    FILE* report=std::fopen(FT_OUTPUT "/bridge.csv","w");
    bool ok=report && R_SUCCEEDED(APT_CheckNew3DS(&is_new)) &&
            run(report,ft_frames(),is_new?"new":"old",SYSCLOCK_ARM11);
    if (report && std::fclose(report)!=0) ok=false;
    return ft_finish(ok,"SM64DS beta-02 foreground component; see bridge.csv")?0:1;
#else
    return run(stdout,2,"host",0)?0:1;
#endif
}
