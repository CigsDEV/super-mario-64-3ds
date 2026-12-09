#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include "affine_image.hpp"
#include "ds2d_objects.hpp"

// BUILD165: the top screen's in-game HUD (engine A sprites over the 3D image:
// coin counter, power meter, red coins, timer) as GPU quads over an OBJ cell
// atlas, drawn straight into the bridge's two 2x planes. Up to BUILD164 every
// HUD change made the PPU rebuild engine A's OBJ planes on the game thread
// (a power-meter palette row defeated its per-sprite reuse: the union box of
// all sprites), then the worker recomposed and re-uploaded 8-row bands of
// both 2x planes: 5.6-8.3 ms of source_2d and 32-114 KB on the Old 3DS every
// ~14 updates. Admitted frames have no 2D but sprites in front of BG0 and the
// backdrop, so the CPU planes are exactly: back = backdrop with the sprites,
// front = the sprites only (bridge_policy::compose_foreground). Anything else
// refuses and keeps the CPU planes (receipt bits below).
namespace sm64ds::render::ds2d {

// Why the top HUD stayed on the CPU planes during play (receipt column
// fallback_2d, bit 30 set; bits 24-28: the atlas's ObjRefusal bits 9-13).
enum HudRefusal : std::uint32_t {
    hud_display=1u<<16,  // not display mode 1 with 3D BG0 alone, forced blank, windows, top LCD not engine A
    hud_effects=1u<<17,  // a BLDCNT effect with OBJ, backdrop (or for brightness BG0) as first target
    hud_priority=1u<<18, // a sprite behind the 3D image (OBJ priority above BG0's)
    hud_objects=1u<<19,  // the atlas refused the sprites (semi-transparent, bitmap, extended palette, full)
    hud_affine=1u<<20,   // a rotated or scaled sprite
    hud_view=1u<<21,     // an exact image is owed (capture, DS display capture) or the dialogue window's register view
    hud_gpu=1u<<22,      // no GPU target for both planes, or the last HUD draw failed
    hud_off=1u<<23,      // SD switch sin-hud-gpu.txt or SM64DS_NATIVE_HUD_OBJECTS=0
};
constexpr std::uint32_t kHudCpu=1u<<30;
inline std::uint32_t hud_receipt(std::uint32_t refusal,std::uint32_t object_refusal=0) noexcept {
    return kHudCpu|refusal|(((object_refusal>>9)&31u)<<24);
}

struct HudRegisters {std::uint32_t dispcnt=0;std::uint16_t bg0cnt=0,bldcnt=0;};

// OBJ sizes by shape and size (ds2d_textures.hpp's kObjSize; this header
// stays free of the atlas so the renderer can include it).
inline constexpr std::uint8_t kHudObjSize[3][4][2]={{{8,8},{16,16},{32,32},{64,64}},{{16,8},{32,8},{32,16},{64,32}},{{8,16},{8,32},{16,32},{32,64}}};

// The registers' part of the admission (no sprite read).
inline std::uint32_t hud_display_refusal(const HudRegisters& r) noexcept {
    const auto d=r.dispcnt;
    if(((d>>16)&3u)!=1u||(d&0x80u)||!(d&8u)||!(d&0x100u)||(d&0x0e00u)||(d&0xe000u))return hud_display;
    const unsigned mode=(r.bldcnt>>6)&3u;
    // Alpha: an OBJ or backdrop first target blends 2D with 2D; BG0 as first
    // target blends the 3D image over what lies behind it, which no admitted
    // sprite is. Brightness: BG0 as first target tones the front plane too.
    if(mode==1&&(r.bldcnt&0x30u))return hud_effects;
    if((mode==2||mode==3)&&(r.bldcnt&0x31u))return hud_effects;
    return 0;
}

// The admitted sprites as ObjCellAtlas input. Identity affine sprites (the
// power meter's pieces, Fix12 scale 1 and no rotation) are rewritten as the
// plain sprites they equal (double size: the cell centred in its box), so
// their quads sample texel centres at any scale. Pointers in f refer to
// scratch and to the caller's VRAM/palette.
struct HudScratch {std::array<std::uint8_t,1024> oam{};std::uint8_t drawn[128]{};};
inline std::uint32_t hud_admit(const HudRegisters& r,const std::uint8_t* oam,const std::uint8_t* vram,
                               const std::uint16_t* palette,HudScratch& s,ObjFrame& f) noexcept {
    f={};
    if(const auto refusal=hud_display_refusal(r))return refusal;
    if(!oam||!vram||!palette)return hud_objects;
    std::memcpy(s.oam.data(),oam,s.oam.size());
    const unsigned bg0_priority=r.bg0cnt&3u;
    unsigned count=0;
    if(r.dispcnt&(1u<<12))for(unsigned i=0;i<128;++i){
        std::uint8_t* e=&s.oam[i*8u];
        unsigned a0=e[0]|(e[1]<<8),a1=e[2]|(e[3]<<8);const unsigned a2=e[4]|(e[5]<<8);
        const bool affine=a0&0x100u;
        if(!affine&&(a0&0x200u))continue;               // disabled
        const unsigned shape=(a0>>14)&3u;if(shape==3)continue;
        if(((a0>>10)&3u)==2)continue;                    // OBJ window: no windows are on
        const unsigned w=kHudObjSize[shape][(a1>>14)&3u][0],h=kHudObjSize[shape][(a1>>14)&3u][1];
        // The cell's screen box by the PPU's rule (scan_obj): 9-bit x, and
        // y wraps only when the whole box (twice the cell when double size)
        // crosses line 256.
        const bool double_size=affine&&(a0&0x200u);
        const int box_w=int(double_size?2*w:w),box_h=int(double_size?2*h:h);
        int x=int(a1&0x1ffu);if(x>=256)x-=512;
        int y=int(a0&0xffu);if(y>=192&&y>=256-box_h)y-=256;
        if(x>=256||x+box_w<=0||y>=192||y+box_h<=0)continue;
        if(affine){
            // Any other matrix may draw anywhere in its box: refused.
            const unsigned group=(a1>>9)&31u;
            auto parameter=[&](unsigned n){const std::uint8_t* p=&s.oam[(group*4u+n)*8u+6u];return int(std::int16_t(p[0]|(p[1]<<8)));};
            if(parameter(0)!=256||parameter(1)||parameter(2)||parameter(3)!=256)return hud_affine;
            if(double_size){x+=int(w/2);y+=int(h/2);
                if(x>=256||x+int(w)<=0||y>=192||y+int(h)<=0)continue;}
            // The plain sprite whose box the same rule puts at (x,y): a
            // negative y is stored as y+256 (>= 256-h: it wraps back).
            a0=(a0&0xfc00u)|(unsigned(y)&0xffu);a1=(a1&0xc000u)|(unsigned(x)&0x1ffu);
            e[0]=std::uint8_t(a0);e[1]=std::uint8_t(a0>>8);e[2]=std::uint8_t(a1);e[3]=std::uint8_t(a1>>8);
        }
        if(((a2>>10)&3u)>bg0_priority)return hud_priority;
        s.drawn[count++]=std::uint8_t(i);
    }
    f.oam=s.oam.data();f.dispcnt=r.dispcnt;f.drawn=s.drawn;f.count=count;
    f.vram=vram;f.vram_mask=0x3ffffu;f.palette=palette;f.split=0xffu;f.obj_alpha=0;
    return 0;
}

// One quad's texel at its box pixel (sx,sy) sampled at (sx+fx, sy+fy) with
// fx,fy in (0,1): draw_affine_object's mapping (the centre is .5,.5). The
// GPU's 2x planes sample each DS pixel at .25 and .75.
inline std::uint32_t hud_texel(const AffineObject& o,double sx,double sy,const std::uint32_t* atlas,unsigned aw,unsigned ah) noexcept {
    const double s=sx/o.w,t=sy/o.h;
    const double u=(double(o.uv[0])*s+double(o.uv[1])*t+double(o.uv[2]))*aw;
    const double v=(double(o.uv[3])*s+double(o.uv[4])*t+double(o.uv[5]))*ah;
    const int tx=int(std::floor(u)),ty=int(std::floor(v));
    if(tx<0||ty<0||tx>=int(aw)||ty>=int(ah))return 0;
    return atlas[std::size_t(ty)*aw+unsigned(tx)];
}

// The bridge's widescreen flags for the HUD planes, as the worker derives
// them from the CPU planes: back extends when each row's 8 edge pixels are
// one colour; front too, or when columns 0 and 255 hold no sprite (BG0's
// edge effect, none here). Only the 16 edge columns are drawn.
struct HudEdges {bool back=false,front=false;};
inline HudEdges hud_edges(const AffineObject* objects,unsigned count,const std::uint32_t* atlas,unsigned aw,unsigned ah,std::uint32_t backdrop) noexcept {
    HudEdges out{true,true};bool clear_columns=true;
    // Only quads over an edge strip matter (back to front); other rows hold
    // the backdrop and nothing in front.
    unsigned edge[128];unsigned edges=0;int y0=192,y1=0;
    for(unsigned k=0;k<count&&k<128&&atlas;++k){const auto& o=objects[k];
        if(o.x>=8&&o.x+int(o.w)<=248)continue;
        edge[edges++]=k;y0=std::min(y0,std::max(0,int(o.y)));y1=std::max(y1,std::min(192,o.y+int(o.h)));}
    for(int y=y0;y<y1;++y){
        std::uint32_t row[16]{};
        for(unsigned n=0;n<edges;++n){const auto& o=objects[edge[n]];
            if(y<o.y||y>=o.y+int(o.h))continue;
            for(unsigned c=0;c<16;++c){const int x=c<8?int(c):int(240+c);
                if(x<o.x||x>=o.x+int(o.w))continue;
                const auto texel=hud_texel(o,x-o.x+.5,y-o.y+.5,atlas,aw,ah);
                if(texel>>24)row[c]=texel; // admitted texels are opaque or empty
            }
        }
        bool front=true,back=true;
        for(unsigned c=1;c<8;++c){
            front=front&&row[c]==row[0]&&row[8+c-1]==row[15];
            const auto b=[&](unsigned i){return row[i]?row[i]:backdrop|0xff000000u;};
            back=back&&b(c)==b(0)&&b(8+c-1)==b(15);
        }
        out.front=out.front&&front;out.back=out.back&&back;
        clear_columns=clear_columns&&!row[0]&&!row[15];
    }
    out.front=out.front||clear_columns;
    return out;
}

// Atlas rows a partial upload must cover. Cells are packed in shelves top
// to bottom; within an epoch a cell never changes and new ones go into the
// last shelf or below it. rows: running maximum of the cells' bottom rows
// this epoch, slack: of their heights (the last shelf starts at most slack
// rows above rows). An upload that covered rows uploaded_rows must send
// [first, last): every row a cell appended since may occupy.
inline void hud_cell_rows(const AffineObject* objects,unsigned count,unsigned atlas_height,unsigned& rows,unsigned& slack) noexcept {
    for(unsigned k=0;k<count;++k){const auto& o=objects[k];   // plain quads: uv[4] = +-h/ah, uv[5] = top (or bottom when flipped)
        const long edge=std::lround(double(o.uv[5])*atlas_height),height=std::lround(std::fabs(double(o.uv[4]))*atlas_height);
        const long bottom=o.uv[4]<0?edge:edge+height;
        rows=std::max(rows,unsigned(std::max(0L,bottom)));slack=std::max(slack,unsigned(height));
    }
}
inline bool hud_upload_rows(unsigned uploaded_rows,unsigned rows,unsigned slack,unsigned atlas_height,unsigned& first,unsigned& last) noexcept {
    last=std::min(atlas_height,(rows+7u)&~7u);
    first=(uploaded_rows-std::min(uploaded_rows,slack))&~7u;
    return first<last;
}

// Rows of the HUD quads' pose in a bridge target. The expand pass samples
// its base mirrored (expand_bridge_planes); a quad drawn into the target
// takes the mirrored rows instead: DS row y lands at NDC 2y/192-1.
inline std::array<float,8> hud_pose_rows(const AffineObject& o) noexcept {
    return {2.f*o.w/256,0,0,2.f*o.x/256-1, 0,2.f*o.h/192,0,2.f*o.y/192-1};
}
}
