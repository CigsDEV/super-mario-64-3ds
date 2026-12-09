#pragma once
#include <cstdint>

// BUILD163: the DS 2D brightness effect (BLDCNT mode 2 up / 3 down, factor
// BLDY) on the bottom screen's native map, drawn by the GPU as one screen
// tone (the compositor's proven brightness quad, as master brightness)
// instead of sending the whole engine B to the CPU bridge. Pause, the star
// and course-clear dims (Stage::PS_Init, LC_Update, VE_Init: every shown BG
// and the backdrop, BLDY 7 down) and the wipes (dWipe_c::AdvanceFade: 0x3f)
// set it; BUILD162 composed the bottom screen on the CPU then (Old 3DS:
// 23.9-27.7 ms update, route_2d 10).
//
// Shared by the PPU admission (ppu_prepare_native_affine, generated patch)
// and the runtime, so both take the same decision. Pure: host-tested.
namespace sm64ds::render::ds2d {

// Why a bottom-screen map stayed on the CPU bridge (bit mask, receipts).
enum MapRefusal : std::uint32_t {
    refuse_none=0,
    refuse_display=1u<<0,      // windows, forced blank or display mode != 1
    refuse_no_map=1u<<1,       // no extended affine tiled BG shown
    refuse_obj=1u<<2,          // OBJ behind the map, or a blended OBJ over overlays
    refuse_view=1u<<3,         // the PPU background view refused (layers, effects)
    refuse_tone_partial=1u<<4, // brightness on some shown BGs only
    refuse_tone_backdrop=1u<<5,// brightness on the BGs but not the backdrop
    refuse_tone_semi=1u<<6,    // semi-transparent/bitmap OBJ under a brightness effect
    refuse_engine=1u<<7,       // not engine B, or the runtime did not ask
    refuse_gpu_failed=1u<<8,   // a GPU map publication failed earlier (runtime retry)
};

struct ScreenTone {
    int brightness=0;          // -16 black .. 16 white, as master brightness
    bool admitted=true;
    bool obj_approximate=false;// OBJ are not first targets but the tone covers them
    std::uint32_t refusal=refuse_none;
};

// dispcnt: engine B DISPCNT; bldcnt/bldy: 0x04001050 / 0x04001054.
// objects: at least one OBJ is drawn; semi: one of them is semi-transparent
// or a bitmap OBJ (their own blend rules apply instead of the brightness).
inline ScreenTone brightness_tone(std::uint32_t dispcnt,unsigned bldcnt,unsigned bldy,bool objects,bool semi) noexcept {
    ScreenTone tone;
    const unsigned mode=(bldcnt>>6)&3u;
    if(mode<2)return tone;
    const unsigned factor=(bldy&31u)>16u?16u:(bldy&31u);
    const unsigned bgs=(dispcnt>>8)&15u,targets=bldcnt&0x3fu;
    const bool obj_shown=objects&&(dispcnt&(1u<<12));
    const bool any=(targets&bgs)||(targets&0x20u)||(obj_shown&&(targets&0x10u));
    if(!factor||!any)return tone; // nothing visible changes
    if((targets&bgs)!=bgs){tone.admitted=false;tone.refusal=refuse_tone_partial;return tone;}
    if(!(targets&0x20u)){tone.admitted=false;tone.refusal=refuse_tone_backdrop;return tone;}
    if(obj_shown&&semi){tone.admitted=false;tone.refusal=refuse_tone_semi;return tone;}
    tone.obj_approximate=obj_shown&&!(targets&0x10u);
    tone.brightness=mode==2?int(factor):-int(factor);
    return tone;
}

// The DS applies BLDY first, then master brightness; the compositor draws
// one tone. Same direction: the product of both factors, rounded. Opposite
// directions cannot be one tone: false (the caller keeps master brightness).
inline bool combine_master(int tone,int master,int& out) noexcept {
    if(!tone){out=master;return true;}
    if(!master){out=tone;return true;}
    if((tone<0)!=(master<0)){out=master;return false;}
    const int a=tone<0?-tone:tone,b=master<0?-master:master;
    const int keep=((16-a)*(16-b)+8)/16;
    const int combined=16-keep;
    out=tone<0?-combined:combined;
    return true;
}

// What the GPU tone does to one 8-bit channel: the compositor's alpha-blended
// quad of colour 0 (down) or 255 (up) with alpha (strength*255+8)/16.
inline unsigned gpu_tone_channel(unsigned c,int brightness) noexcept {
    if(!brightness)return c;
    const unsigned strength=unsigned(brightness<0?-brightness:brightness);
    const unsigned a=(strength*255u+8u)/16u;
    const unsigned src=brightness<0?0u:255u;
    return (src*a+c*(255u-a)+127u)/255u;
}
// The DS 2D engine's brightness on one 8-bit channel expanded from 6 bits
// (third_party ppu.cpp brightness(): exact DS rounding).
inline unsigned ds_tone_channel(unsigned c,int brightness) noexcept {
    if(!brightness)return c;
    const bool up=brightness>0;const unsigned factor=unsigned(up?brightness:-brightness);
    unsigned v=c>>2;
    v=up?v+((63u-v)*factor+8u)/16u:v-(v*factor+7u)/16u;
    return (v<<2)|(v>>4);
}
}
