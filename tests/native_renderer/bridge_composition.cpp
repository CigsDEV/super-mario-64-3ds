#include "../../source/integrated_native/renderer/bridge_composition.hpp"
#include <cassert>
#include <array>

using sm64ds::render::bridge_policy::Pixel;
using sm64ds::render::bridge_policy::foreground;
using sm64ds::render::bridge_policy::ForegroundPlanes;
using sm64ds::render::bridge_policy::compose_foreground;

namespace {
struct Batch {
    static constexpr unsigned capacity=257;
    std::uint32_t front[capacity],resolved[capacity],expected[capacity],actual[capacity];
    std::uint8_t fl[capacity],fp[capacity],bl[capacity],bp[capacity],window[capacity],obj[capacity];
    unsigned count=0;
    Pixel state{};
    bool windows=false,own_alpha=false;

    void check(){
        const ForegroundPlanes planes{front,resolved,fl,fp,bl,bp,windows?window:nullptr,own_alpha?obj:nullptr};
        const bool any=compose_foreground(planes,actual,count,state.geometry_priority,state.blend,state.alpha,state.brightness);
        bool expected_any=false;
        for(unsigned i=0;i<count;++i){
            assert(actual[i]==expected[i]);
            expected_any|=expected[i]!=0;
        }
        assert(any==expected_any);
        count=0;
    }
    void add(Pixel p){
        const unsigned i=count++;
        front[i]=p.front;resolved[i]=p.resolved;
        fl[i]=p.front_layer;fp[i]=p.front_priority;bl[i]=p.back_layer;bp[i]=p.back_priority;
        window[i]=p.window;obj[i]=p.obj_alpha;
        if(!windows)p.window=63;
        if(!own_alpha)p.obj_alpha=0;
        expected[i]=foreground(p);
        if(count==capacity)check();
    }
};
}

int main(){
    Pixel p;p.front=0xfff0e0d0;p.resolved=0xff102030;
    // A dialogue's brightness applies inside its effect window, never outside.
    p.blend=0xc1;p.brightness=8;
    assert(foreground(p)==0x80000000u);
    p.window=31;assert(foreground(p)==0);
    p.window=63;p.blend=0x81;assert(foreground(p)==0x80ffffffu);
    p.brightness=31;assert(foreground(p)==0xffffffffu);
    // A window which removes BG0 must expose the 2D/background, including
    // backdrop-only regions; these used to leak native geometry.
    p.window=62;assert(foreground(p)==p.resolved);
    // BG0 beats a tied BG; a tied OBJ remains visible above geometry.
    p={};p.resolved=0xffabcdef;p.front_layer=3;p.front_priority=0;
    assert(foreground(p)==0);
    p.front_layer=4;assert(foreground(p)==p.resolved);
    p.front_layer=3;p.geometry_priority=1;assert(foreground(p)==p.resolved);
    // Peach/dialogue 2D alpha must use the live geometry underneath, not a
    // black placeholder. 8/8 keeps half of each; 0/16 and 16/0 are endpoints.
    p.front=0xfff0e0d0;p.blend=0x148;p.alpha=0x0808;
    assert(foreground(p)==0x80f0e0d0u);
    p.alpha=0x1000;assert(foreground(p)==0x00f0e0d0u);
    p.alpha=0x0010;assert(foreground(p)==0xfff0e0d0u);
    p.alpha=0x0808;p.window=31;assert(foreground(p)==p.resolved);
    // Bitmap OBJ uses its own alpha; forced semi OBJ ignores effect-disable.
    p.front_layer=0x84;p.obj_alpha=4;p.blend=0x100;
    assert(foreground(p)==0x40f0e0d0u);
    p.window=30;assert(foreground(p)==p.resolved);
    using sm64ds::render::bridge_policy::geometry_effect_edge;
    assert(geometry_effect_edge(0x70000000,63,0xe1,7));
    assert(!geometry_effect_edge(0xff000000,63,0xe1,7));
    assert(geometry_effect_edge(0,31,0xe1,7));
    assert(!geometry_effect_edge(0,30,0xe1,7));
    // A sky hidden behind a logo must extend alone, with inward-reflected
    // samples at both edges. Never copy that logo or an OBJ to a side strip.
    static std::array<std::uint32_t,256*192> front,back,sky;
    static std::array<std::uint8_t,256*192> fl,bl;
    fl.fill(2);bl.fill(3);front.fill(0xffff0000);
    for(unsigned y=0;y<192;++y)for(unsigned x=0;x<256;++x)back[y*256+x]=0xff000000u|x;
    // No single foreground BG covers all strips; BG3 does.
    for(unsigned y=0;y<192;++y)fl[y*256]=4;
    assert(sm64ds::render::bridge_policy::sky_strips(front.data(),back.data(),fl.data(),bl.data(),sky.data(),0,0,true));
    assert(sky[0]==0xff00001fu&&sky[31]==0xff000000u);
    assert(sky[32]==0xff0000ffu&&sky[63]==0xff0000e0u);
    // The central DS image expands a six-bit channel by repeating its high
    // two bits. The adjacent sky strip must reach exactly the same white.
    assert(sm64ds::render::bridge_policy::sky_strips(front.data(),back.data(),fl.data(),bl.data(),sky.data(),0x88,16,true));
    assert(sky[0]==0xffffffffu);
    bl[0]=5;fl[0]=4;
    assert(!sm64ds::render::bridge_policy::sky_strips(front.data(),back.data(),fl.data(),bl.data(),sky.data(),0,0,true));
    // The production loop must equal foreground() for every layer/priority
    // combination (and out-of-range fields) under every blend state shape.
    Batch batch;
    std::uint32_t seed=0x1234567u;
    auto random=[&]{seed=seed*1664525u+1013904223u;return seed;};
    const unsigned blends[]={0,1,0x41,0x81,0xc1,0x101,0x141,0x1c1,0x3f3f,0x2e81,0xe1,0x13f};
    const unsigned alphas[]={0,0x0808,0x1000,0x0010,0x0a06,0x1f1f,0x0f01};
    unsigned checked=0;
    for(unsigned gp=0;gp<5;++gp)for(unsigned blend:blends)for(unsigned alpha:alphas)for(unsigned brightness:{0u,7u,16u,31u}){
        batch.state={};
        batch.state.geometry_priority=gp;batch.state.blend=blend;batch.state.alpha=alpha;batch.state.brightness=brightness;
        for(unsigned fl=0;fl<9;++fl)for(unsigned semi:{0u,128u})for(unsigned fp=0;fp<6;++fp)for(unsigned bl=0;bl<7;++bl)for(unsigned bp=0;bp<6;++bp){
            Pixel q;q.front=random()|0x01000000u;q.resolved=random();q.front_layer=fl|semi;q.front_priority=fp;
            q.back_layer=bl;q.back_priority=bp;q.geometry_priority=gp;q.window=63;q.obj_alpha=0;
            q.blend=blend;q.alpha=alpha;q.brightness=brightness;
            batch.add(q);++checked;
        }
        batch.check();
    }
    assert(checked>1000000);
    // Exercise every relevant window mask and the OBJ alpha endpoints and
    // register fallback together in the same output plane.
    batch.windows=batch.own_alpha=true;
    checked=0;
    const unsigned windows[]={0,1,32,33,62,63};
    const unsigned objs[]={0,4,16,17,31};
    for(unsigned gp=0;gp<5;++gp)for(unsigned blend:blends)for(unsigned alpha:{0u,0x0808u,0x0a06u,0x1f1fu})for(unsigned brightness:{0u,16u}){
        batch.state.geometry_priority=gp;batch.state.blend=blend;batch.state.alpha=alpha;batch.state.brightness=brightness;
        for(unsigned fl=0;fl<9;++fl)for(unsigned semi:{0u,128u})for(unsigned fp=0;fp<6;++fp)for(unsigned bl=0;bl<7;++bl)for(unsigned bp=0;bp<6;++bp)
        for(unsigned window:windows)for(unsigned obj:objs){
            Pixel q;q.front=random()|0x01000000u;q.resolved=random();q.front_layer=fl|semi;q.front_priority=fp;
            q.back_layer=bl;q.back_priority=bp;q.geometry_priority=gp;q.window=window;q.obj_alpha=obj;
            q.blend=blend;q.alpha=alpha;q.brightness=brightness;
            batch.add(q);++checked;
        }
        batch.check();
    }
    assert(checked>60000000);
    // All four input shapes with unusual layer/priority bytes and register
    // values. Include layers 31/32, geometry priorities beyond the byte
    // range, and brightening with zero strength (RGB is still white).
    for(bool windows_present:{false,true})for(bool alpha_present:{false,true}){
        batch.windows=windows_present;batch.own_alpha=alpha_present;
        for(unsigned gp:{0u,4u,31u,255u,256u,~0u})for(unsigned blend:{0u,0x81u,0x1c1u,0x80000140u}){
            Pixel q;q.geometry_priority=gp;q.blend=blend;q.alpha=0x1000;
            batch.state=q;
            for(unsigned fl=0;fl<256;++fl)for(unsigned fp=0;fp<256;++fp){
                q.front=random();q.resolved=random();q.front_layer=fl;q.front_priority=fp;
                q.back_layer=(fl+fp)&255u;q.back_priority=(fp+32)&255u;
                q.window=(fl^fp)&255u;q.obj_alpha=(fl+3*fp)&255u;
                batch.add(q);
            }
            batch.check();
        }
    }
    // All transparent, including the zero-length dispatch.
    batch.windows=batch.own_alpha=false;
    batch.state={};
    for(unsigned i=0;i<16;++i)batch.add(batch.state);
    batch.check();batch.check();
}
