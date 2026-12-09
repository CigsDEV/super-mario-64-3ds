// BUILD163: DS 2D -> GPU texture conversions (ds2d_textures.hpp) against the
// CPU PPU bridge (third_party ppu.cpp: ppu_prepare_candidates_cached +
// ppu_compose_candidates) on authored engine B states. Pixel-exact:
//  1. text BGs (4/8 bpp, extended palettes, every size, flips, scroll):
//     one decoded texture sampled with a wrapped offset;
//  2. the extended affine map: one decoded texture sampled through the
//     production map UV (affine_image_uv) at pixel centres;
//  3. OBJ: one atlas of deduplicated cells drawn as quads back to front
//     (plain, flipped, rotated, double size; 1D/2D mapping; ext palettes).
// It proves the conversion and the sampling arithmetic, not PICA hardware.
#include "ntr/ppu.h"
#include "ntr/mmio.h"
#include "ntr/vram_bus.h"
#include "ds2d_textures.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
extern "C" {volatile int sm64ds_gpu_affine_ready=0,sm64ds_gpu_affine_wanted=0;}
namespace ntr {
uint8_t* g_region[8]{};bool g_region_identity[8]{};
bool io_ready(){return true;}
uint64_t io_read(uint32_t a,unsigned size){uint64_t v=0;std::memcpy(&v,host_ptr(a),size);return v;}
void gx_render(Framebuffer&){std::abort();}
VramBanks* io_vram_banks(){return nullptr;}
}
namespace ds2d=sm64ds::render::ds2d;
namespace {
constexpr unsigned kRegs=0x04001000,kBgPalette=0x05000400,kObjPalette=0x05000600,kBgVram=0x06200000,kObjVram=0x06600000,kOam=0x07000400;
constexpr unsigned kBgExt=0x06898000,kObjExt=0x068a0000;
std::uint32_t seed=12345;
unsigned rnd(){seed=seed*1103515245u+12345u;return seed>>8;}
void half(unsigned a,unsigned v){auto h=uint16_t(v);std::memcpy(ntr::host_ptr(a),&h,2);}
void word(unsigned a,unsigned v){std::memcpy(ntr::host_ptr(a),&v,4);}
void byte(unsigned a,unsigned v){*static_cast<uint8_t*>(ntr::host_ptr(a))=uint8_t(v);}
template<class T>const T* at(unsigned a){return static_cast<const T*>(ntr::host_ptr(a));}
ntr::Framebuffer zero,reference;
void cpu_bridge(){
    const auto view=ntr::ppu_prepare_candidates_cached(ntr::ENGINE_B);
    ntr::ppu_compose_candidates(view,zero,reference,false);
}
unsigned long long checked=0,content=0;
void compare(const std::vector<uint32_t>& expected,const char* what,unsigned k){
    for(unsigned i=0;i<256u*192u;++i){
        if(((expected[i]^reference.px[i/256][i%256])&0xffffffu)!=0){
            std::fprintf(stderr,"%s case %u pixel %u,%u: native %08x bridge %08x\n",what,k,i%256,i/256,expected[i],reference.px[i/256][i%256]);
            std::abort();}
    }
    checked+=256u*192u;
    // Coverage: pixels the layer or the OBJ drew (not the backdrop).
    const uint32_t backdrop=ds2d::argb(at<uint16_t>(kBgPalette)[0]);
    for(unsigned i=0;i<256u*192u;++i)content+=((expected[i]^backdrop)&0xffffffu)!=0;
}
void randomize_palettes(){
    for(unsigned i=0;i<256;++i){half(kBgPalette+i*2,rnd()&32767);half(kObjPalette+i*2,rnd()&32767);}
    for(unsigned i=0;i<16384;++i)half(kBgExt+i*2,rnd()&32767);   // four 8 KiB BG slots (bank H)
    for(unsigned i=0;i<4096;++i)half(kObjExt+i*2,rnd()&32767);   // OBJ slot (bank I)
}
}
int main(){
    const unsigned sizes[]={0,0,0x400000,0,0x2000,0x800,0x900000,0x800};
    for(unsigned i:{2,4,5,6,7}){ntr::g_region[i]=static_cast<uint8_t*>(std::calloc(1,sizes[i]));assert(ntr::g_region[i]);}
    byte(0x04000248,0x82);byte(0x04000249,0x83); // BG and OBJ extended palettes mapped (engine B)
    unsigned text_cases=0,affine_cases=0,obj_cases=0,cells=0,reused=0;
    // 1. Text BGs: BG0 alone, mode 0.
    for(unsigned k=0;k<48;++k){
        randomize_palettes();
        const unsigned size=k%4,bpp8=(k/4)%2,ext=bpp8&&(k/8)%2,slot2=ext&&(k%3==0);
        const unsigned char_base=(k*3)%4,screen_base=24+(k%4)*2;
        for(unsigned i=0;i<0x10000;++i)byte(kBgVram+char_base*0x4000+i,(rnd()%7)?rnd():0);
        for(unsigned i=0;i<4096;++i)half(kBgVram+screen_base*0x800+i*2,rnd()&0xffff&(bpp8?0xffffu:0xffffu));
        word(kRegs,0x10100u|(ext?(1u<<30):0u));
        half(kRegs+8,(char_base<<2)|(bpp8<<7)|(screen_base<<8)|(slot2<<13)|(size<<14));
        const unsigned hofs=rnd()&511,vofs=rnd()&511;half(kRegs+0x10,hofs);half(kRegs+0x12,vofs);
        half(kRegs+0x50,0);
        cpu_bridge();
        ds2d::TiledBg bg;bg.screen=at<uint8_t>(kBgVram+screen_base*0x800);bg.chars=at<uint8_t>(kBgVram+char_base*0x4000);
        bg.tiles_w=size&1?64:32;bg.tiles_h=size&2?64:32;bg.bpp8=bpp8;bg.palette=at<uint16_t>(kBgPalette);
        bg.ext_palette=ext?at<uint16_t>(kBgExt+(slot2?2:0)*8192):nullptr;
        const unsigned w=bg.tiles_w*8,h=bg.tiles_h*8;std::vector<uint32_t> raster(std::size_t(w)*h);
        ds2d::decode_tiled_bg(bg,raster.data());
        std::vector<uint32_t> out(256*192);const uint32_t backdrop=ds2d::argb(at<uint16_t>(kBgPalette)[0]);
        for(unsigned y=0;y<192;++y)for(unsigned x=0;x<256;++x){
            const uint32_t t=raster[((y+vofs)&(h-1))*w+((x+hofs)&(w-1))];out[y*256+x]=(t>>24)?t:backdrop;}
        compare(out,"text BG",k);++text_cases;
    }
    // 2. The extended affine map (BG3, mode 5) through the production UV.
    for(unsigned k=0;k<40;++k){
        randomize_palettes();
        const unsigned size=k%4,ext=(k/4)%2,wrap=(k/8)%2,char_base=1+k%3,screen_base=k%2?20:28;
        for(unsigned i=0;i<0x10000;++i)byte(kBgVram+char_base*0x4000+i,(rnd()%5)?rnd():0);
        const unsigned tiles=16u<<size;
        for(unsigned i=0;i<tiles*tiles&&i<8192;++i)half(kBgVram+screen_base*0x800+i*2,rnd()&0xffff);
        word(kRegs,0x10805u|(ext?(1u<<30):0u));
        half(kRegs+14,(char_base<<2)|(screen_base<<8)|(wrap<<13)|(size<<14));
        const int angle=int(rnd()%64)-32,scale=200+int(rnd()%120);
        const int pa=scale-angle*angle/16,pb=angle*4,pc=-angle*4,pd=scale-angle*angle/16;
        const int ref_x=int(rnd()%(tiles*8*256))-int(tiles*4*256),ref_y=int(rnd()%(tiles*8*256))-int(tiles*4*256);
        half(kRegs+0x30,unsigned(pa));half(kRegs+0x32,unsigned(pb));half(kRegs+0x34,unsigned(pc));half(kRegs+0x36,unsigned(pd));
        word(kRegs+0x38,unsigned(ref_x)&0x0fffffffu);word(kRegs+0x3c,unsigned(ref_y)&0x0fffffffu);
        half(kRegs+0x50,0);
        cpu_bridge();
        ds2d::TiledBg bg;bg.screen=at<uint8_t>(kBgVram+screen_base*0x800);bg.chars=at<uint8_t>(kBgVram+char_base*0x4000);
        bg.tiles_w=bg.tiles_h=tiles;bg.bpp8=true;bg.extended=true;bg.palette=at<uint16_t>(kBgPalette);
        bg.ext_palette=ext?at<uint16_t>(kBgExt+3*8192):nullptr;
        const unsigned w=tiles*8;std::vector<uint32_t> raster(std::size_t(w)*w);ds2d::decode_tiled_bg(bg,raster.data());
        sm64ds::render::AffineImage image;image.pixels=raster.data();image.width=image.height=w;
        image.x=ref_x;image.y=ref_y;image.xx=int16_t(pa);image.xy=int16_t(pb);image.yx=int16_t(pc);image.yy=int16_t(pd);image.wrap=wrap;
        const auto uv=sm64ds::render::affine_image_uv(image);
        std::vector<uint32_t> out(256*192);const uint32_t backdrop=ds2d::argb(at<uint16_t>(kBgPalette)[0]);
        for(unsigned y=0;y<192;++y)for(unsigned x=0;x<256;++x){
            // Vertex shader: uv rows over the unit quad (x/256, y/192), at the pixel centre.
            const double X=(x+.5)/256,Y=(y+.5)/192;
            const double u=(double(uv[0])*X+double(uv[1])*Y+double(uv[2]))*w,v=(double(uv[3])*X+double(uv[4])*Y+double(uv[5]))*w;
            int tx=int(std::floor(u)),ty=int(std::floor(v));
            uint32_t t=0;
            if(wrap){tx&=int(w)-1;ty&=int(w)-1;t=raster[std::size_t(ty)*w+tx];}
            else if(tx>=0&&ty>=0&&tx<int(w)&&ty<int(w))t=raster[std::size_t(ty)*w+tx];
            out[y*256+x]=(t>>24)?t:backdrop;
        }
        compare(out,"affine map",k);++affine_cases;
    }
    // 3. OBJ only: one atlas, quads back to front.
    for(unsigned k=0;k<64;++k){
        randomize_palettes();
        for(unsigned i=0;i<0x20000;++i)byte(kObjVram+i,(rnd()%4)?rnd():0);
        const unsigned one_d=k%2,boundary=(k/2)%4,ext=(k/8)%2;
        word(kRegs,0x11000u|(one_d<<4)|(boundary<<20)|(ext?(1u<<31):0u));
        half(kRegs+0x50,0);
        for(unsigned i=0;i<128;++i){
            unsigned a0=0x200,a1=0,a2=0;
            if(i<40){
                const unsigned shape=rnd()%3,size=rnd()%4,c256=rnd()%3==0,affine=i%7==3,dbl=affine&&(rnd()%2);
                const bool duplicate=i>=4&&i%5==0; // same cell as an earlier entry: one atlas cell
                a0=(rnd()&0xff)|(affine<<8)|(dbl<<9)|(c256<<13)|(shape<<14);
                a1=(rnd()&0x1ff)|(affine?((rnd()%8)<<9):((rnd()%4)<<12))|(size<<14);
                a2=(rnd()&0x3ff)|((rnd()%4)<<10)|((rnd()%16)<<12);
                if(duplicate){const uint8_t* p=at<uint8_t>(kOam+(i-4)*8);
                    a0=(a0&~0xff00u)|((p[0]|(p[1]<<8))&0xff00u)&~0x0300u;a1=(a1&0x31ffu)|((p[2]|(p[3]<<8))&0xc000u);a2=(p[4]|(p[5]<<8));}
            }
            half(kOam+i*8,a0);half(kOam+i*8+2,a1);half(kOam+i*8+4,a2);
            const int angle=int(rnd()%96)-48,scale=180+int(rnd()%150);
            half(kOam+i*8+6,unsigned(i%4==0?scale:i%4==1?angle*3:i%4==2?-angle*3:scale+angle));
        }
        cpu_bridge();
        ds2d::ObjSource source;source.oam=at<uint8_t>(kOam);source.dispcnt=uint32_t(ntr::io_read(kRegs,4));
        source.vram=at<uint8_t>(kObjVram);source.palette=at<uint16_t>(kObjPalette);source.ext_palette=at<uint16_t>(kObjExt);
        ds2d::ObjAtlas atlas;
        if(!ds2d::build_obj_atlas(source,atlas,1024)){std::fprintf(stderr,"OBJ case %u: atlas over 256x1024\n",k);std::abort();}
        std::vector<uint32_t> out(256*192,ds2d::argb(at<uint16_t>(kBgPalette)[0]));
        ds2d::draw_obj_quads(atlas,out.data());
        compare(out,"OBJ atlas",k);++obj_cases;cells+=atlas.cells;reused+=atlas.reused;
    }
    std::printf("PASS: %u text BGs, %u affine maps, %u OBJ scenes (%u atlas cells, %u reused): %llu pixels equal to the CPU bridge, %llu of them drawn content\n",
        text_cases,affine_cases,obj_cases,cells,reused,checked,content);
    if(content<checked/3){std::fprintf(stderr,"too little drawn content\n");std::abort();}
    for(unsigned i:{2,4,5,6,7})std::free(ntr::g_region[i]);
}
