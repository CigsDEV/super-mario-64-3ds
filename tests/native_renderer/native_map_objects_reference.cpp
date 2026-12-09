// BUILD164: the bottom map's sprites as GPU quads (native_map_objects_patch +
// ds2d::ObjCellAtlas) and engine B's brightness per plane. Authored engine B
// inputs as native_map_tone_reference. For every publication the GPU picture
// is modelled twice: from the BUILD163 planes (the PPU draws the sprites) and
// from the BUILD164 planes plus quads. They must be equal pixel for pixel,
// and equal to the full CPU PPU (within 3/255 where the GPU blends). With a
// pause dim the quads keep the sprites bright, as the DS does: the toned
// picture matches the CPU PPU's real effect everywhere (BUILD163 toned the
// icons too). This proves admission, atlas, UV and order; not PICA sampling.
#include "ntr/ppu.h"
#include "ntr/mmio.h"
#include "ntr/vram_bus.h"
#include "platform/3ds/native_renderer/ds2d_textures.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
extern "C" {volatile int sm64ds_gpu_affine_ready=0,sm64ds_gpu_affine_wanted=0;}
namespace ntr {
uint8_t* g_region[8]{};bool g_region_identity[8]{};
bool io_ready(){return true;}
uint64_t io_read(uint32_t a,unsigned size){uint64_t v=0;std::memcpy(&v,host_ptr(a),size);return v;}
void gx_render(Framebuffer&){std::abort();}
VramBanks* io_vram_banks(){return nullptr;}
extern bool (*ppu_native_objects_hook)(const sm64ds::render::ds2d::ObjFrame&);
}
namespace ds2d=sm64ds::render::ds2d;
using sm64ds::render::AffineObject;
static void half(unsigned a,unsigned v){auto h=uint16_t(v);std::memcpy(ntr::host_ptr(a),&h,2);}
static void word(unsigned a,unsigned v){std::memcpy(ntr::host_ptr(a),&v,4);}
static uint32_t over(uint32_t pixel,uint32_t top){
    const unsigned a=top>>24;if(!a)return pixel;if(a==255u)return top;
    uint32_t out=0xff000000u;
    for(unsigned s=0;s<24;s+=8){const unsigned f=(top>>s)&255u,b=(pixel>>s)&255u;out|=((f*a+b*(255u-a)+127u)/255u)<<s;}
    return out;
}
static uint32_t toned(uint32_t c,int brightness){
    if(!brightness)return c;uint32_t out=c&0xff000000u;
    for(unsigned s=0;s<24;s+=8)out|=uint32_t(ds2d::gpu_tone_channel((c>>s)&255u,brightness))<<s;return out;
}
static unsigned channel_diff(uint32_t a,uint32_t b){
    unsigned d=0;for(unsigned s=0;s<24;s+=8){const unsigned x=(a>>s)&255u,y=(b>>s)&255u;d=std::max(d,x>y?x-y:y-x);}return d;
}
// The hook as the runtime installs it (game_runtime.cpp native_objects_take,
// without its same-input shortcut).
static ds2d::ObjCellAtlas* atlas;static AffineObject quads[128];static unsigned quad_count=0;static uint32_t quad_refusal=0;
static bool calls=false;
static bool take(const ds2d::ObjFrame& frame){
    calls=true;quad_count=0;
    return atlas->place(frame,quads,quad_count,quad_refusal,true);
}
static uint32_t pixels_out[256*192];
// The map passes of scene_renderer.cpp draw_map_passes.
static void picture(const ntr::PpuGpuAffineLayer& layer,const ntr::Framebuffer& fg,const ntr::Framebuffer* back,
                    const AffineObject* objects,unsigned count,int tone,bool tone_objects,uint32_t* out){
    for(unsigned y=0;y<192;++y)for(unsigned x=0;x<256;++x){
        int sx=(layer.ref_x+int(x)*layer.pa+int(y)*layer.pb)>>8,sy=(layer.ref_y+int(x)*layer.pc+int(y)*layer.pd)>>8;
        if(layer.wrap){sx&=layer.width-1;sy&=layer.height-1;}
        uint32_t pixel=toned(layer.backdrop,tone);
        if(unsigned(sx)<unsigned(layer.width)&&unsigned(sy)<unsigned(layer.height)){
            const uint32_t texel=layer.raster[unsigned(sy)*layer.width+unsigned(sx)];if(texel>>24)pixel=over(pixel,toned(texel,tone));}
        out[y*256+x]=pixel;
    }
    for(unsigned k=0;k<count;++k)if(objects[k].before)ds2d::draw_affine_object(objects[k],atlas->pixels(),atlas->width,atlas->height(),out,tone_objects?tone:0);
    for(unsigned y=0;y<192;++y)for(unsigned x=0;x<256;++x){
        uint32_t pixel=out[y*256+x];
        if(layer.text_count){
            if(back)pixel=over(pixel,toned(back->px[y][x],tone));
            for(unsigned t=0;t<layer.text_count;++t){const auto& text=layer.text[t];
                pixel=over(pixel,toned(text.raster[unsigned((int(y)+text.vofs)&(text.height-1))*unsigned(text.width)+unsigned((int(x)+text.hofs)&(text.width-1))],tone));}
        }
        out[y*256+x]=over(pixel,toned(fg.px[y][x],tone));
    }
    for(unsigned k=0;k<count;++k)if(!objects[k].before)ds2d::draw_affine_object(objects[k],atlas->pixels(),atlas->width,atlas->height(),out,tone_objects?tone:0);
}
int main(){
    const unsigned sizes[]={0,0,0x400000,0,0x2000,0x800,0x900000,0x800};
    for(unsigned i:{2,4,5,6,7}){ntr::g_region[i]=static_cast<uint8_t*>(std::calloc(1,sizes[i]));assert(ntr::g_region[i]);}
    atlas=new ds2d::ObjCellAtlas;
    constexpr unsigned regs=0x04001000;
    for(unsigned i=0;i<256;++i){half(0x05000400+i*2,(i*197+31)&32767);half(0x05000600+i*2,(i*311+157)&32767);}
    auto* chars=static_cast<uint8_t*>(ntr::host_ptr(0x06200000));
    for(unsigned i=0;i<32768;++i)chars[i]=i%5?uint8_t(i*13+i/8):0;
    auto* affine=static_cast<uint8_t*>(ntr::host_ptr(0x06210000));
    for(unsigned i=0;i<65536;++i)affine[i]=i%7?uint8_t(i*19+i/64):0;
    for(unsigned i=0;i<1024;++i){half(0x0620c000+i*2,((i%3)?(i%127+1):0)|((i&3)<<12));half(0x0620c800+i*2,((i%5)?0:(i%63+1)));}
    for(unsigned i=0;i<256;++i)half(0x0620f800+i*2,(i*7)%1024);
    auto* obj=static_cast<uint8_t*>(ntr::host_ptr(0x06600000));
    static ntr::Framebuffer fg[2],behind[2],zero,cpu;
    static uint32_t planes_picture[256*192],quads_picture[256*192];
    struct Totals {unsigned cases=0,taken=0,refused=0,layered=0,before=0,affine=0,semi=0,toned=0,shortcuts=0;unsigned long long pixels=0,sprite_pixels=0;unsigned worst=0;} n;
    // kind: 0 plain map, 1 overlay in front of the sprites (BG0/BG1 prio 0-1, sprites 2),
    // 2 sprites in front of the overlay (prio 0), 3 GPU text layers (split),
    // 4 semi-transparent sprites blended on the GPU (no overlay), 5 interleaved (refused),
    // 6 256-colour sprites with extended palettes (refused).
    auto scene=[&](unsigned k,unsigned kind){
        const bool layered=kind==3;
        unsigned display=0x11813;                             // BG3 extended affine + OBJ (1D, 32-byte boundary)
        if(kind!=0&&kind!=4)display|=0x300;                     // BG0, BG1
        if(k&8)display&=~0x10u;                                 // 2D OBJ mapping
        if(kind==6)display|=0x80000000u;                        // extended OBJ palettes
        word(regs,display);half(regs+8,0x1800);half(regs+10,layered?0x1900:0x1901);half(regs+14,0x1f12);
        for(unsigned i=0;i<0x20000;++i)obj[i]=uint8_t(i%5?i*17+i/32+(k>>4)*3:0);
        for(unsigned i=0;i<128;++i)half(0x07000400+i*8,0x200);
        const unsigned sprites=6+k%7;
        for(unsigned i=0;i<sprites;++i){
            const unsigned e=0x07000400+(10+i)*8;
            unsigned priority=kind==1?2u:kind==2?0u:kind==3?(i%3):kind==5?(i%3):(i&1)+1u;
            const bool c256=(i%4)==3;
            const unsigned shape=(i+k)%3,size=kind==4?0u:(i*7+k)%3;
            unsigned a0=((14+i*19+k*7)&0xff)|(shape<<14)|(c256?0x2000u:0u);
            if(kind==4&&(i%3)==1)a0|=0x400;                     // semi-transparent
            unsigned a1=((i*41+k*23)%240)|(size<<14)|(((i+k)&1)?0x1000u:0u)|(((i+k)&2)?0x2000u:0u);
            half(e,a0);half(e+2,a1);half(e+4,((i*9+k)&0x3ff)|(priority<<10)|((i%5)<<12));
        }
        // The arrow: rotated, double-size every other case, at angle k.
        {const double angle=k*0.37;const int s=int(std::lround(std::sin(angle)*256)),c=int(std::lround(std::cos(angle)*256));
         const unsigned scale_den=256+(k%5)*24;
         half(0x07000406,unsigned(c*256/int(scale_den)));half(0x0700040e,unsigned(-s*256/int(scale_den)));
         half(0x07000416,unsigned(s*256/int(scale_den)));half(0x0700041e,unsigned(c*256/int(scale_den)));
         const unsigned priority=kind==1?2u:kind==2?0u:1u;
         half(0x07000400+9*8,((kind==4?150:60+k*3)&0xff)|0x100|((k&1)?0x200u:0u)|(0u<<14));
         half(0x07000402+9*8,((100+k*5)%230)|(1u<<14));half(0x07000404+9*8,40|(priority<<10)|(2<<12));}
        const int move=int(k%16)-8;
        word(regs+0x38,unsigned(move*431));word(regs+0x3c,unsigned(move*-719));
        half(regs+0x30,unsigned(256+move*3));half(regs+0x32,7u);half(regs+0x34,unsigned(-7));half(regs+0x36,unsigned(256+move*3));
        half(regs+0x10,k*3);half(regs+0x16,k*5);
        half(regs+0x50,kind==4?0x2800:0);half(regs+0x52,kind==4?0x060a:0);half(regs+0x54,0);
    };
    auto run=[&](unsigned k,unsigned kind,uint32_t expect_refusal){
        scene(k,kind);
        const bool layered=kind==3;
        // BUILD163: the PPU draws the sprites into the planes.
        ntr::ppu_native_objects_hook=nullptr;ntr::PpuGpuAffineLayer planes_layer{};
        for(unsigned pass=0;pass<2;++pass)assert(ntr::ppu_prepare_native_affine(ntr::ENGINE_B,fg[0],planes_layer,layered?&behind[0]:nullptr));
        // BUILD164: the same inputs with the hook.
        ntr::ppu_native_objects_hook=take;calls=false;ntr::PpuGpuAffineLayer quads_layer{};
        const bool admitted=ntr::ppu_prepare_native_affine(ntr::ENGINE_B,fg[1],quads_layer,layered?&behind[1]:nullptr);
        ntr::ppu_native_objects_hook=nullptr;
        if(!admitted||!calls){std::fprintf(stderr,"case=%u kind=%u admitted=%u hook called=%u refusal=%x\n",k,kind,unsigned(admitted),unsigned(calls),
            unsigned(ntr::ppu_native_affine_refusal()));std::abort();}
        ++n.cases;
        const bool taken=quad_refusal==0;
        if(expect_refusal){
            if(taken||quad_refusal!=expect_refusal){std::fprintf(stderr,"case=%u kind=%u: refusal %x, expected %x\n",k,kind,unsigned(quad_refusal),unsigned(expect_refusal));std::abort();}
            ++n.refused;
        }else if(!taken&&kind==4&&quad_refusal==ds2d::obj_semi)++n.refused; // a semi sprite over another: planes
        else if(!taken){std::fprintf(stderr,"case=%u kind=%u refused (%x)\n",k,kind,unsigned(quad_refusal));std::abort();}
        else{++n.taken;for(unsigned q=0;q<quad_count;++q){n.before+=quads[q].before;}}
        if(quads_layer.text_count)++n.layered;
        if(layered&&!quads_layer.text_count){std::fprintf(stderr,"case=%u: layers not on the GPU\n",k);std::abort();}
        picture(planes_layer,fg[0],layered?&behind[0]:nullptr,nullptr,0,0,false,planes_picture);
        picture(quads_layer,fg[1],layered?&behind[1]:nullptr,quads,taken?quad_count:0,0,false,quads_picture);
        const auto view=ntr::ppu_prepare_candidates_cached(ntr::ENGINE_B);
        ntr::ppu_compose_candidates(view,zero,cpu,false);
        unsigned sprite_pixels=0;
        for(unsigned i=0;i<256*192;++i){
            if(planes_picture[i]!=quads_picture[i]){
                std::fprintf(stderr,"case=%u kind=%u pixel=%u,%u planes=%08x quads=%08x\n",k,kind,i%256,i/256,planes_picture[i],quads_picture[i]);std::abort();}
            const unsigned d=channel_diff(quads_picture[i],cpu.px[i/256][i%256]);
            if(d>(kind==4?3u:0u)){std::fprintf(stderr,"case=%u kind=%u pixel=%u,%u gpu=%08x cpu=%08x\n",k,kind,i%256,i/256,quads_picture[i],cpu.px[i/256][i%256]);std::abort();}
            n.worst=std::max(n.worst,d);
            if(taken&&(fg[0].px[i/256][i%256]!=fg[1].px[i/256][i%256]||(layered&&behind[0].px[i/256][i%256]!=behind[1].px[i/256][i%256])))++sprite_pixels;
        }
        n.sprite_pixels+=sprite_pixels;n.pixels+=256*192;
        if(taken)for(unsigned q=0;q<quad_count;++q)if(quads[q].uv[1]!=0.f||quads[q].uv[3]!=0.f)++n.affine;
        if(kind==4&&taken)++n.semi;
    };
    unsigned k=0;
    for(unsigned round=0;round<12;++round){
        run(k++,0,0);run(k++,1,0);run(k++,2,0);run(k++,3,0);run(k++,4,0);
        run(k++,5,ds2d::obj_priority);run(k++,6,ds2d::obj_unsupported);
    }
    // The pause dim (BLDY 7 down, shown BGs and backdrop, OBJ left out):
    // the planes and the map take it, the quads do not, as on the DS.
    for(unsigned round=0;round<8;++round){
        scene(k,round&1?1:0);
        ntr::ppu_native_objects_hook=take;calls=false;
        half(regs+0x50,(3u<<6)|0x20|0x08|((round&1)?0x03u:0u));half(regs+0x54,7);
        ntr::PpuGpuAffineLayer layer{};
        for(unsigned pass=0;pass<2;++pass)assert(ntr::ppu_prepare_native_affine(ntr::ENGINE_B,fg[1],layer,nullptr));
        ntr::ppu_native_objects_hook=nullptr;
        assert(calls&&quad_refusal==0);
        int brightness=0;bool approximate=false;assert(ntr::ppu_native_affine_tone(brightness,approximate)&&brightness==-7);
        picture(layer,fg[1],nullptr,quads,quad_count,brightness,false,quads_picture);
        const auto view=ntr::ppu_prepare_candidates_cached(ntr::ENGINE_B);
        ntr::ppu_compose_candidates(view,zero,cpu,false);
        for(unsigned i=0;i<256*192;++i){const unsigned d=channel_diff(quads_picture[i],cpu.px[i/256][i%256]);
            if(d>3u){std::fprintf(stderr,"pause case=%u pixel=%u,%u gpu=%08x cpu=%08x\n",k,i%256,i/256,quads_picture[i],cpu.px[i/256][i%256]);std::abort();}
            n.worst=std::max(n.worst,d);}
        ++n.toned;++k;n.pixels+=256*192;
    }
    // Content keyed cells: the same sprites again add nothing and upload nothing.
    {scene(3,0);ntr::ppu_native_objects_hook=take;ntr::PpuGpuAffineLayer layer{};
     assert(ntr::ppu_prepare_native_affine(ntr::ENGINE_B,fg[1],layer,nullptr)&&quad_refusal==0);
     const auto added=atlas->added;const auto generation=atlas->generation();
     for(unsigned again=0;again<3;++again){assert(ntr::ppu_prepare_native_affine(ntr::ENGINE_B,fg[1],layer,nullptr)&&quad_refusal==0);++n.shortcuts;}
     ntr::ppu_native_objects_hook=nullptr;
     if(atlas->added!=added||atlas->generation()!=generation){std::fprintf(stderr,"unchanged sprites changed the atlas\n");std::abort();}}
    if(!n.before||!n.affine||!n.semi||!n.layered||!n.sprite_pixels){
        std::fprintf(stderr,"class not exercised: before=%u affine=%u semi=%u layered=%u resets=%llu\n",n.before,n.affine,n.semi,n.layered,(unsigned long long)atlas->resets);std::abort();}
    std::printf("PASS: %u publications (%u as quads, %u refused, %u with GPU text layers, %u semi-transparent), %u pause dims, "
                "%llu pixels (planes+quads == BUILD163 planes, CPU PPU within %u/255), %llu sprite pixels moved to quads, "
                "%u quads before the layers, %u rotated, atlas cells=%u added=%llu resets=%llu height=%u\n",
        n.cases,n.taken,n.refused,n.layered,n.semi,n.toned,n.pixels,n.worst,n.sprite_pixels,n.before,n.affine,
        atlas->cells(),(unsigned long long)atlas->added,(unsigned long long)atlas->resets,atlas->height());
    for(unsigned i:{2,4,5,6,7})std::free(ntr::g_region[i]);
    delete atlas;
}
