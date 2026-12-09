#pragma once
#include "affine_image.hpp"
#include "ds2d_objects.hpp"
#include "ds2d_tone.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// BUILD163 building blocks for a bottom screen with no per-frame CPU pixel
// work: DS 2D content converted to GPU textures when it changes (at level
// load or in the loading screen for the map, its tiles and palettes), then
// drawn with texture coordinates only.
//
//  * decode_tiled_bg: a whole text or extended-affine tiled BG (tiles, map,
//    palette or extended palette) to one ARGB texture. Scroll is a texture
//    offset (repeat), rotation the affine UV of affine_image_uv.
//  * build_obj_atlas: every drawn OAM entry's cell decoded once into a
//    shared atlas (cells deduplicated by tile, size, colours) plus the quads
//    that draw them back to front (priority, then OAM order).
//  * obj_affine_uv: the UV rows of a rotated/scaled OBJ quad, sampled at
//    pixel centres, that select the DS integer texel.
//
// ARGB is the PPU's (third_party ppu.cpp bgr555): alpha 0xff opaque, 0
// transparent (palette index 0). Host tests compare these against the CPU
// PPU bridge on authored states (tests/native_renderer/ds2d_textures_reference.cpp).
// BUILD164: ObjCellAtlas is the runtime form of the OBJ atlas: a persistent
// texture whose cells are keyed by their content, so a sprite that moves,
// rotates, blinks or changes frame back to a known cell costs no pixel work
// and no upload (scene_renderer.cpp draws the quads; tests/native_renderer/
// native_map_objects_reference.cpp checks them against the CPU planes).
namespace sm64ds::render::ds2d {

inline std::uint32_t argb(std::uint16_t c) noexcept {
    const std::uint32_t r=c&31u,g=(c>>5)&31u,b=(c>>10)&31u;
    return 0xff000000u|((r<<3|r>>3)<<16)|((g<<3|g>>3)<<8)|(b<<3|b>>3);
}

struct TiledBg {
    const std::uint8_t* screen=nullptr;   // map entries (16-bit, little endian)
    const std::uint8_t* chars=nullptr;    // character base
    unsigned tiles_w=32,tiles_h=32;       // 32/64 (text), 16..128 (extended affine)
    bool bpp8=false;                      // extended affine: always 8 bpp
    bool extended=false;                  // extended affine: linear map rows
    const std::uint16_t* palette=nullptr; // 256 BG colours
    const std::uint16_t* ext_palette=nullptr; // 16x256 slot colours (8 bpp, DISPCNT bit 30), or null
};

// Screen entry address of tile (tx,ty): text maps are 32x32 blocks of 2 KB.
inline std::size_t tiled_entry(const TiledBg& bg,unsigned tx,unsigned ty) noexcept {
    if(bg.extended)return (std::size_t(ty)*bg.tiles_w+tx)*2u;
    const unsigned block=(ty>>5)*(bg.tiles_w>>5)+(tx>>5);
    return std::size_t(block)*0x800u+((ty&31u)*32u+(tx&31u))*2u;
}

// out: (tiles_w*8) x (tiles_h*8) ARGB, row-major. Bytes written once per
// map, tile or palette change; nothing per frame.
inline void decode_tiled_bg(const TiledBg& bg,std::uint32_t* out) noexcept {
    const unsigned width=bg.tiles_w*8u;
    std::uint32_t colors[4096];
    const bool ext=bg.bpp8&&bg.ext_palette;
    const unsigned count=ext?4096u:256u;
    for(unsigned i=0;i<count;++i)colors[i]=argb(ext?bg.ext_palette[i]:bg.palette[i]);
    for(unsigned ty=0;ty<bg.tiles_h;++ty)for(unsigned tx=0;tx<bg.tiles_w;++tx){
        const std::size_t at=tiled_entry(bg,tx,ty);
        const unsigned se=unsigned(bg.screen[at])|(unsigned(bg.screen[at+1])<<8);
        const unsigned tile=se&0x3ffu;const bool hflip=se&0x400u,vflip=se&0x800u;
        const unsigned base=bg.bpp8?(ext?(se>>12)*256u:0u):(se>>12)*16u;
        const std::uint8_t* texels=bg.chars+std::size_t(tile)*(bg.bpp8?64u:32u);
        for(unsigned y=0;y<8;++y){
            const unsigned fy=vflip?7u-y:y;const std::uint8_t* row=texels+fy*(bg.bpp8?8u:4u);
            std::uint32_t* dst=out+std::size_t(ty*8u+y)*width+tx*8u;
            for(unsigned x=0;x<8;++x){
                const unsigned fx=hflip?7u-x:x;
                const unsigned index=bg.bpp8?row[fx]:(row[fx>>1]>>((fx&1u)*4u))&15u;
                dst[x]=index?colors[base+index]:0u;
            }
        }
    }
}

// ---- OBJ ---------------------------------------------------------------------
inline constexpr std::uint8_t kObjSize[4][4][2]={
    {{8,8},{16,16},{32,32},{64,64}},{{16,8},{32,8},{32,16},{64,32}},{{8,16},{8,32},{16,32},{32,64}},{{0,0},{0,0},{0,0},{0,0}}};

struct ObjSource {
    const std::uint8_t* oam=nullptr;      // 1 KiB, engine B: 0x07000400
    std::uint32_t dispcnt=0;
    const std::uint8_t* vram=nullptr;     // OBJ VRAM, wrapped at vram_mask
    std::uint32_t vram_mask=0x1ffffu;
    const std::uint16_t* palette=nullptr; // 256 OBJ colours
    const std::uint16_t* ext_palette=nullptr; // 16x256 (DISPCNT bit 31), or null
};
struct ObjQuad {
    std::int16_t x=0,y=0;                 // screen box origin (may be negative)
    std::uint16_t box_w=0,box_h=0;        // drawn box (double size: 2x the cell)
    std::uint16_t u=0,v=0,w=0,h=0;        // cell in the atlas
    bool hflip=false,vflip=false,affine=false;
    std::int16_t pa=256,pb=0,pc=0,pd=256;
    std::uint8_t priority=0,index=0;
};
struct ObjAtlas {
    unsigned width=256,height=0;          // height: power of two, 8..max
    std::vector<std::uint32_t> pixels;    // width x height ARGB
    std::vector<ObjQuad> quads;           // back to front
    unsigned cells=0,reused=0,unsupported=0; // unsupported: bitmap/window OBJ (stay on the CPU path)
};

namespace detail {
struct CellKey {std::uint32_t tile,shape_size,colours;bool operator==(const CellKey& o)const noexcept{return tile==o.tile&&shape_size==o.shape_size&&colours==o.colours;}};
}

// Decode every drawn OAM entry of one screen into atlas cells (shelf packed,
// 256 texels wide). Returns false when the cells do not fit max_height.
inline bool build_obj_atlas(const ObjSource& s,ObjAtlas& atlas,unsigned max_height=512) {
    atlas.quads.clear();atlas.pixels.clear();atlas.height=0;atlas.cells=atlas.reused=atlas.unsupported=0;
    if(!(s.dispcnt&(1u<<12)))return true;
    const bool one_d=s.dispcnt&(1u<<4);const std::uint32_t boundary=32u<<((s.dispcnt>>20)&3u);
    const bool ext_palettes=(s.dispcnt&0x80000000u)&&s.ext_palette;
    struct Cell {detail::CellKey key;unsigned u,v;};
    std::vector<Cell> cells;std::vector<std::uint32_t> staging;
    unsigned shelf_x=0,shelf_y=0,shelf_h=0;
    struct Pending {ObjQuad quad;unsigned order;};
    std::vector<Pending> pending;
    for(unsigned i=0;i<128;++i){
        const std::uint8_t* e=s.oam+i*8u;
        const unsigned a0=e[0]|(e[1]<<8),a1=e[2]|(e[3]<<8),a2=e[4]|(e[5]<<8);
        const bool affine=a0&0x100u;
        if(!affine&&(a0&0x200u))continue;           // hidden
        const unsigned mode=(a0>>10)&3u,shape=(a0>>14)&3u,size=(a1>>14)&3u;
        if(shape==3)continue;
        if(mode>=2){++atlas.unsupported;continue;}  // window / bitmap OBJ
        const unsigned w=kObjSize[shape][size][0],h=kObjSize[shape][size][1];
        const bool dbl=affine&&(a0&0x200u);
        const unsigned bw=dbl?w*2:w,bh=dbl?h*2:h;
        int x=int(a1&0x1ffu);if(x>=256)x-=512;
        int y=int(a0&0xffu);if(y>=192&&y>=256-int(bh))y-=256;
        if(x+int(bw)<=0||x>=256||y+int(bh)<=0||y>=192)continue;
        const bool c256=a0&0x2000u;const unsigned tile=a2&0x3ffu,pal=(a2>>12)&15u;
        // Colours: 4 bpp palette row, 8 bpp standard or extended slot.
        const std::uint32_t colours=c256?(ext_palettes?0x100u|pal:0x200u):pal;
        const detail::CellKey key{tile,shape*4+size|(c256?16u:0u),colours};
        ObjQuad q;q.x=std::int16_t(x);q.y=std::int16_t(y);q.box_w=std::uint16_t(bw);q.box_h=std::uint16_t(bh);
        q.w=std::uint16_t(w);q.h=std::uint16_t(h);q.affine=affine;q.priority=std::uint8_t((a2>>10)&3u);q.index=std::uint8_t(i);
        q.hflip=!affine&&(a1&0x1000u);q.vflip=!affine&&(a1&0x2000u);
        if(affine){const unsigned group=(a1>>9)&31u;
            auto parameter=[&](unsigned k){const std::uint8_t* p=s.oam+(group*4u+k)*8u+6u;return std::int16_t(p[0]|(p[1]<<8));};
            q.pa=parameter(0);q.pb=parameter(1);q.pc=parameter(2);q.pd=parameter(3);}
        const Cell* found=nullptr;for(const auto& c:cells)if(c.key==key){found=&c;break;}
        if(found){q.u=std::uint16_t(found->u);q.v=std::uint16_t(found->v);++atlas.reused;}
        else{
            if(shelf_x+w>atlas.width){shelf_y+=shelf_h;shelf_x=0;shelf_h=0;}
            if(shelf_y+h>max_height)return false;
            q.u=std::uint16_t(shelf_x);q.v=std::uint16_t(shelf_y);
            cells.push_back({key,shelf_x,shelf_y});shelf_x+=w;shelf_h=std::max(shelf_h,h);
            const unsigned need=shelf_y+shelf_h;
            if(staging.size()<std::size_t(atlas.width)*need)staging.resize(std::size_t(atlas.width)*need,0u);
            // Decode the cell exactly as the OBJ engine addresses its tiles.
            const unsigned step=c256?64u:32u,columns=w/8u;
            for(unsigned ty=0;ty<h;++ty)for(unsigned tx=0;tx<w;++tx){
                const unsigned trow=ty>>3,tcol=tx>>3,fy=ty&7u,fx=tx&7u;
                const std::uint32_t address=one_d?tile*boundary+(trow*columns+tcol)*step:tile*32u+trow*1024u+tcol*step;
                const std::uint32_t at=(address+fy*(c256?8u:4u)+(c256?fx:fx/2u))&s.vram_mask;
                unsigned index=s.vram[at];if(!c256)index=(fx&1u)?index>>4:index&15u;
                std::uint32_t colour=0;
                if(index)colour=!c256?argb(s.palette[pal*16u+index]):ext_palettes?argb(s.ext_palette[pal*256u+index]):argb(s.palette[index]);
                staging[std::size_t(q.v+ty)*atlas.width+q.u+tx]=colour;
            }
            ++atlas.cells;
        }
        pending.push_back({q,i});
    }
    unsigned height=8;while(height<shelf_y+shelf_h)height*=2;
    if(height>max_height)return false;
    atlas.height=height;atlas.pixels.assign(std::size_t(atlas.width)*height,0u);
    std::copy(staging.begin(),staging.end(),atlas.pixels.begin());
    // Painter's order: the GPU draws back to front with the alpha test; the
    // DS shows the lowest priority value, then the lowest OAM index.
    std::stable_sort(pending.begin(),pending.end(),[](const Pending& a,const Pending& b){
        return a.quad.priority!=b.quad.priority?a.quad.priority>b.quad.priority:a.order>b.order;});
    atlas.quads.reserve(pending.size());for(const auto& p:pending)atlas.quads.push_back(p.quad);
    return true;
}

// UV rows of an affine OBJ quad over its box, in atlas texels:
//   u = r[0]*px + r[1]*py + r[2], v = r[3]*px + r[4]*py + r[5]
// with (px,py) the pixel centre relative to the box origin (sx+0.5, sy+0.5).
// At centres they land 1/512 texel past the DS integer texel
// ((P*(s - box/2))>>8) + cell/2, never across a texel boundary.
inline std::array<double,6> obj_affine_uv(const ObjQuad& q) noexcept {
    const double cx=.5+q.box_w/2,cy=.5+q.box_h/2; // centre offset of pixel 0
    return {q.pa/256.0,q.pb/256.0,-(q.pa*cx+q.pb*cy)/256.0+q.w/2+q.u+1.0/512,
            q.pc/256.0,q.pd/256.0,-(q.pc*cx+q.pd*cy)/256.0+q.h/2+q.v+1.0/512};
}

// The GPU's picture of the atlas quads, nearest sampling and the alpha test,
// drawn into a 256x192 ARGB plane (out keeps what lies below). This is the
// reference the host test compares with the CPU PPU, and the semantics the
// map pass must reproduce.
inline void draw_obj_quads(const ObjAtlas& atlas,std::uint32_t* out) noexcept {
    for(const auto& q:atlas.quads){
        const auto uv=q.affine?obj_affine_uv(q):std::array<double,6>{};
        for(int sy=0;sy<int(q.box_h);++sy){const int py=q.y+sy;if(py<0||py>=192)continue;
            for(int sx=0;sx<int(q.box_w);++sx){const int px=q.x+sx;if(px<0||px>=256)continue;
                int tx,ty;
                if(q.affine){
                    const double u=uv[0]*(sx+.5)+uv[1]*(sy+.5)+uv[2],v=uv[3]*(sx+.5)+uv[4]*(sy+.5)+uv[5];
                    tx=int(std::floor(u))-q.u;ty=int(std::floor(v))-q.v;
                    if(tx<0||ty<0||tx>=int(q.w)||ty>=int(q.h))continue; // clamp-to-border: transparent
                }else{tx=q.hflip?int(q.w)-1-sx:sx;ty=q.vflip?int(q.h)-1-sy:sy;}
                const std::uint32_t texel=atlas.pixels[std::size_t(q.v+ty)*atlas.width+q.u+tx];
                if(texel>>24)out[py*256+px]=texel;
            }
        }
    }
}

// ---- BUILD164: persistent OBJ cell atlas --------------------------------------
// Cells are appended (shelf packed, 256 texels wide) and found again by a
// 64-bit hash of everything their texels depend on: tile bytes, the colours
// of their palette row, size, colour mode, rotation margin and blend alpha.
// Two pixel buffers alternate by epoch: a reset (scene change, atlas full)
// starts the other buffer, so the image the render worker may still upload
// (the previous capture) keeps its own. Within an epoch texels of a placed
// cell never change; appends only write texels no published quad samples.
// Rotated (affine) cells carry a transparent margin as wide as the cell:
// the DS draws nothing outside the cell, and sampling stays inside the
// margin for any rotation of a double-size box (checked per update).
class ObjCellAtlas {
public:
    static constexpr unsigned width=256,small_height=128,large_height=256;
    static constexpr unsigned capacity=128; // quads per update (all of OAM)
    unsigned height() const noexcept {return height_;}
    unsigned epoch() const noexcept {return epoch_;}
    std::uint64_t generation() const noexcept {return generation_;}
    const std::uint32_t* pixels() const noexcept {return height_?buffer_[epoch_&1u].data():nullptr;}
    unsigned cells() const noexcept {return unsigned(cells_.size());}
    std::size_t bytes() const noexcept {return (buffer_[0].capacity()+buffer_[1].capacity())*4u;}
    std::uint64_t added=0,resets=0,hashed_bytes=0;
    // A new scene starts a new epoch at the next update that may reset.
    void forget() noexcept {stale_=true;}
    // Quads of f's sprites, back to front, into out (capacity entries).
    // may_reset: no image still being drawn samples the other buffer.
    // False with refusal set: nothing was published, the planes keep them.
    bool place(const ObjFrame& f,AffineObject* out,unsigned& count,std::uint32_t& refusal,bool may_reset){
        count=0;refusal=0;
        if(!(f.dispcnt&(1u<<12))||!f.count)return true;
        if(!f.oam||!f.vram||!f.palette||!f.drawn||f.count>capacity){refusal=obj_unsupported;return false;}
        const bool one_d=f.dispcnt&(1u<<4);const std::uint32_t boundary=32u<<((f.dispcnt>>20)&3u);
        unsigned wanted_n=0;bool any_semi=false;
        unsigned min_priority=3,max_priority=0;
        for(unsigned k=0;k<f.count;++k){
            const unsigned i=f.drawn[k];const std::uint8_t* e=f.oam+i*8u;
            const unsigned a0=e[0]|(e[1]<<8),a1=e[2]|(e[3]<<8),a2=e[4]|(e[5]<<8);
            const bool affine=a0&0x100u;
            if(!affine&&(a0&0x200u))continue;
            const unsigned mode=(a0>>10)&3u,shape=(a0>>14)&3u,size=(a1>>14)&3u;
            if(shape==3)continue;
            const bool c256=a0&0x2000u;
            if(mode>=2||(c256&&(f.dispcnt&0x80000000u))){refusal=obj_unsupported;return false;}
            const bool semi=mode==1;
            if(semi&&(!f.obj_alpha||f.overlay)){refusal=obj_semi;return false;}
            Want& w=wanted_[wanted_n++];w={};
            w.index=i;w.semi=semi;any_semi|=semi;
            w.cw=kObjSize[shape][size][0];w.ch=kObjSize[shape][size][1];
            const bool dbl=affine&&(a0&0x200u);
            w.bw=dbl?w.cw*2:w.cw;w.bh=dbl?w.ch*2:w.ch;
            int x=int(a1&0x1ffu);if(x>=256)x-=512;
            int y=int(a0&0xffu);if(y>=192&&y>=256-int(w.bh))y-=256;
            w.x=x;w.y=y;w.affine=affine;w.c256=c256;w.priority=(a2>>10)&3u;
            min_priority=std::min(min_priority,w.priority);max_priority=std::max(max_priority,w.priority);
            w.hflip=!affine&&(a1&0x1000u);w.vflip=!affine&&(a1&0x2000u);
            w.margin_w=affine?w.cw:0u;w.margin_h=affine?w.ch:0u;
            if(affine){const unsigned group=(a1>>9)&31u;
                auto parameter=[&](unsigned n){const std::uint8_t* p=f.oam+(group*4u+n)*8u+6u;return int(std::int16_t(p[0]|(p[1]<<8)));};
                w.pa=parameter(0);w.pb=parameter(1);w.pc=parameter(2);w.pd=parameter(3);
                // Integer texels at the box corners (the extremes: linear).
                int lo_u=1<<30,hi_u=-(1<<30),lo_v=1<<30,hi_v=-(1<<30);
                for(int sy:{0,int(w.bh)-1})for(int sx:{0,int(w.bw)-1}){
                    const int u=((w.pa*(sx-int(w.bw)/2)+w.pb*(sy-int(w.bh)/2))>>8)+int(w.cw)/2;
                    const int v=((w.pc*(sx-int(w.bw)/2)+w.pd*(sy-int(w.bh)/2))>>8)+int(w.ch)/2;
                    lo_u=std::min(lo_u,u);hi_u=std::max(hi_u,u);lo_v=std::min(lo_v,v);hi_v=std::max(hi_v,v);
                }
                if(lo_u<-int(w.margin_w)||hi_u>int(w.cw+w.margin_w)-1||lo_v<-int(w.margin_h)||hi_v>int(w.ch+w.margin_h)-1){refusal=obj_range;return false;}
            }
            // The cell's source: its tile rows as the OBJ engine addresses
            // them, then the colours of its palette row.
            const unsigned step=c256?64u:32u,columns=w.cw/8u,rows=w.ch/8u,pal=(a2>>12)&15u;
            w.tile=a2&0x3ffu;
            const std::uint16_t* colours=c256?f.palette:f.palette+pal*16u;
            const unsigned colour_count=c256?256u:16u;
            std::uint64_t h=0xcbf29ce484222325ull;
            auto mix=[&](std::uint32_t value){h^=value;h*=0x100000001b3ull;h^=h>>29;};
            mix(w.cw|(w.ch<<8)|(unsigned(c256)<<16)|(unsigned(affine)<<17)|(unsigned(semi)<<18));
            mix(semi?f.obj_alpha:0u);
            for(unsigned c=0;c<colour_count;c+=2)mix(colours[c]|(std::uint32_t(colours[c+1])<<16));
            for(unsigned trow=0;trow<rows;++trow){
                const std::uint32_t at=row_address(w,trow,one_d,boundary,step,columns);
                for(unsigned b=0;b<columns*step;b+=4){const std::uint8_t* s=f.vram;const std::uint32_t m=f.vram_mask;
                    mix(std::uint32_t(s[(at+b)&m])|(std::uint32_t(s[(at+b+1)&m])<<8)|(std::uint32_t(s[(at+b+2)&m])<<16)|(std::uint32_t(s[(at+b+3)&m])<<24));}
            }
            hashed_bytes+=rows*columns*step+colour_count*2u;
            w.hash=h;w.colours=colours;
        }
        // Where the quads go relative to the planes. With GPU text layers the
        // PPU splits at their priority; over a CPU overlay all sprites must
        // be in front of it (OBJ wins ties) or all behind it (no GPU-blended
        // overlay pixel over them); otherwise they stay in the planes.
        bool before_all=false;
        if(f.split==0xffu&&f.overlay&&wanted_n){
            if(max_priority<=f.overlay_min)before_all=false;
            else if(min_priority>f.overlay_max&&!f.overlay_blended)before_all=true;
            else{refusal=obj_priority;return false;}
        }
        // A semi-transparent quad blends over what is below it; the planes
        // blend it over the map only: no other sprite may share its pixels.
        if(any_semi)for(unsigned a=0;a<wanted_n;++a){if(!wanted_[a].semi)continue;
            for(unsigned b=0;b<wanted_n;++b){if(a==b)continue;const Want& p=wanted_[a];const Want& q=wanted_[b];
                if(p.x<q.x+int(q.bw)&&q.x<p.x+int(p.bw)&&p.y<q.y+int(q.bh)&&q.y<p.y+int(p.bh)){refusal=obj_semi;return false;}}}
        // Cells: known, or new and packed after the others.
        const bool first=!height_;
        if(first||(stale_&&may_reset))reset(height_?height_:small_height);
        if(!fit(wanted_n)){
            if(!may_reset){refusal=obj_atlas;return false;}
            reset(large_height);
            if(!fit(wanted_n)){refusal=obj_atlas;return false;}
        }
        std::uint32_t* const pixels=buffer_[epoch_&1u].data();
        bool appended=false;
        for(unsigned k=0;k<wanted_n;++k){Want& w=wanted_[k];if(w.cell>=0)continue;
            for(unsigned j=0;j<k&&w.cell<0;++j)if(wanted_[j].hash==w.hash&&wanted_[j].cell>=0)w.cell=wanted_[j].cell;
            if(w.cell>=0)continue;
            const unsigned sw=w.cw+2u*w.margin_w,sh=w.ch+2u*w.margin_h;
            if(shelf_x_+sw>width){shelf_y_+=shelf_h_;shelf_x_=0;shelf_h_=0;}
            Cell cell{w.hash,std::uint16_t(shelf_x_+w.margin_w),std::uint16_t(shelf_y_+w.margin_h)};
            shelf_x_+=sw;shelf_h_=std::max(shelf_h_,sh);
            const unsigned step=w.c256?64u:32u,columns=w.cw/8u;
            const std::uint32_t alpha=w.semi?(f.obj_alpha<<24):0xff000000u;
            for(unsigned ty=0;ty<w.ch;++ty)for(unsigned tx=0;tx<w.cw;++tx){
                const std::uint32_t at=row_address(w,ty>>3,one_d,boundary,step,columns)+(tx>>3)*step+(ty&7u)*(w.c256?8u:4u)+(w.c256?(tx&7u):(tx&7u)/2u);
                unsigned index=f.vram[at&f.vram_mask];if(!w.c256)index=(tx&1u)?index>>4:index&15u;
                pixels[std::size_t(cell.v+ty)*width+cell.u+tx]=index?(argb(w.colours[index])&0xffffffu)|alpha:0u;
            }
            w.cell=int(cells_.size());cells_.push_back(cell);++added;appended=true;
        }
        if(appended)++generation_;
        // Back to front: priority, then OAM order (the CPU planes' rule).
        unsigned order[capacity];for(unsigned k=0;k<wanted_n;++k)order[k]=k;
        std::stable_sort(order,order+wanted_n,[&](unsigned a,unsigned b){
            const Want& p=wanted_[a];const Want& q=wanted_[b];
            return p.priority!=q.priority?p.priority>q.priority:p.index>q.index;});
        const double aw=width,ah=height_;
        for(unsigned k=0;k<wanted_n;++k){const Want& w=wanted_[order[k]];const Cell& c=cells_[unsigned(w.cell)];
            AffineObject& o=out[count++];o={};
            o.x=std::int16_t(w.x);o.y=std::int16_t(w.y);o.w=std::uint16_t(w.bw);o.h=std::uint16_t(w.bh);
            o.before=f.split!=0xffu?w.priority>f.split:before_all;
            if(w.affine){
                ObjQuad q;q.box_w=std::uint16_t(w.bw);q.box_h=std::uint16_t(w.bh);q.w=std::uint16_t(w.cw);q.h=std::uint16_t(w.ch);
                q.u=c.u;q.v=c.v;q.pa=std::int16_t(w.pa);q.pb=std::int16_t(w.pb);q.pc=std::int16_t(w.pc);q.pd=std::int16_t(w.pd);
                const auto r=obj_affine_uv(q);
                o.uv={float(r[0]*w.bw/aw),float(r[1]*w.bh/aw),float(r[2]/aw),float(r[3]*w.bw/ah),float(r[4]*w.bh/ah),float(r[5]/ah)};
            }else{
                // Pixel centres land on texel centres (s*w = column + 1/2).
                o.uv={float((w.hflip?-double(w.cw):double(w.cw))/aw),0.f,float((w.hflip?c.u+w.cw:c.u)/aw),
                      0.f,float((w.vflip?-double(w.ch):double(w.ch))/ah),float((w.vflip?c.v+w.ch:c.v)/ah)};
            }
        }
        return true;
    }
private:
    struct Cell {std::uint64_t hash;std::uint16_t u,v;}; // u,v: the cell's first texel (inside its margin)
    struct Want {
        unsigned index=0,cw=0,ch=0,bw=0,bh=0,priority=0,margin_w=0,margin_h=0,tile=0;int x=0,y=0;
        bool affine=false,c256=false,hflip=false,vflip=false,semi=false;int pa=256,pb=0,pc=0,pd=256;
        std::uint64_t hash=0;const std::uint16_t* colours=nullptr;int cell=-1;
    };
    // First byte of tile row trow (1D: consecutive tiles; 2D: 32-tile rows).
    static std::uint32_t row_address(const Want& w,unsigned trow,bool one_d,std::uint32_t boundary,unsigned step,unsigned columns) noexcept {
        return one_d?w.tile*boundary+trow*columns*step:w.tile*32u+trow*1024u;
    }
    Want wanted_[capacity];
    std::vector<std::uint32_t> buffer_[2];
    unsigned height_=0,epoch_=0;std::uint64_t generation_=0;bool stale_=false;
    std::vector<Cell> cells_;unsigned shelf_x_=0,shelf_y_=0,shelf_h_=0;
    void reset(unsigned height){
        ++epoch_;height_=height;stale_=false;++resets;++generation_;
        auto& buffer=buffer_[epoch_&1u];buffer.assign(std::size_t(width)*height,0u);
        cells_.clear();shelf_x_=shelf_y_=shelf_h_=0;
    }
    // Marks the known cells; true when the new ones fit (dry shelf run).
    bool fit(unsigned n){
        unsigned x=shelf_x_,y=shelf_y_,h=shelf_h_;
        for(unsigned k=0;k<n;++k){Want& w=wanted_[k];w.cell=-1;
            for(unsigned c=0;c<cells_.size();++c)if(cells_[c].hash==w.hash){w.cell=int(c);break;}
            if(w.cell>=0)continue;
            bool repeat=false;for(unsigned j=0;j<k;++j)if(wanted_[j].cell<0&&wanted_[j].hash==w.hash){repeat=true;break;}
            if(repeat)continue;
            const unsigned sw=w.cw+2u*w.margin_w,sh=w.ch+2u*w.margin_h;
            if(sw>width)return false;
            if(x+sw>width){y+=h;x=0;h=0;}
            if(y+sh>height_)return false;
            x+=sw;h=std::max(h,sh);
        }
        return true;
    }
};

// The GPU's picture of one quad (nearest sampling, the material's tone
// stage, alpha blend of the texel over out), as the map pass draws it: the
// host tests' model.
inline void draw_affine_object(const AffineObject& o,const std::uint32_t* atlas,unsigned atlas_width,unsigned atlas_height,std::uint32_t* out,int brightness=0) noexcept {
    for(int sy=0;sy<int(o.h);++sy){const int py=o.y+sy;if(py<0||py>=192)continue;
        for(int sx=0;sx<int(o.w);++sx){const int px=o.x+sx;if(px<0||px>=256)continue;
            const double s=(sx+.5)/o.w,t=(sy+.5)/o.h;
            const double u=(double(o.uv[0])*s+double(o.uv[1])*t+double(o.uv[2]))*atlas_width;
            const double v=(double(o.uv[3])*s+double(o.uv[4])*t+double(o.uv[5]))*atlas_height;
            const int tx=int(std::floor(u)),ty=int(std::floor(v));
            if(tx<0||ty<0||tx>=int(atlas_width)||ty>=int(atlas_height))continue; // clamp: never reached by a placed quad
            std::uint32_t texel=atlas[std::size_t(ty)*atlas_width+unsigned(tx)];
            const unsigned a=texel>>24;if(!a)continue;
            if(brightness){std::uint32_t toned=texel&0xff000000u;
                for(unsigned b=0;b<24;b+=8)toned|=std::uint32_t(gpu_tone_channel((texel>>b)&255u,brightness))<<b;texel=toned;}
            std::uint32_t& d=out[py*256+px];
            if(a==255u){d=texel;continue;}
            std::uint32_t r=0xff000000u;
            for(unsigned b=0;b<24;b+=8){const unsigned f=(texel>>b)&255u,g=(d>>b)&255u;r|=((f*a+g*(255u-a)+127u)/255u)<<b;}
            d=r;
        }
    }
}
}
