// BUILD163: the bottom map under a BLDCNT brightness effect stays native
// (native_map_tone_patch). Authored engine B inputs as affine_front_reference;
// the full CPU PPU is the oracle. The GPU picture is modelled as the runtime
// draws it: map raster or backdrop, behind plane, text layers, foreground,
// then the compositor's screen tone (ds2d::gpu_tone_channel). This proves the
// admission and the arithmetic, not PICA sampling or hardware.
#include "ntr/ppu.h"
#include "ntr/mmio.h"
#include "ntr/vram_bus.h"
#include "platform/3ds/native_renderer/ds2d_tone.hpp"
#include <cassert>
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
}
namespace ds2d=sm64ds::render::ds2d;
static void half(unsigned a,unsigned v){auto h=uint16_t(v);std::memcpy(ntr::host_ptr(a),&h,2);}
static void word(unsigned a,unsigned v){std::memcpy(ntr::host_ptr(a),&v,4);}
static uint32_t over(uint32_t pixel,uint32_t top){
    const unsigned a=top>>24;if(!a)return pixel;if(a==255u)return top;
    uint32_t out=0xff000000u;
    for(unsigned s=0;s<24;s+=8){const unsigned f=(top>>s)&255u,b=(pixel>>s)&255u;out|=((f*a+b*(255u-a)+127u)/255u)<<s;}
    return out;
}
static unsigned channel_diff(uint32_t a,uint32_t b){
    unsigned d=0;for(unsigned s=0;s<24;s+=8){const unsigned x=(a>>s)&255u,y=(b>>s)&255u;d=std::max(d,x>y?x-y:y-x);}return d;
}
int main(){
    const unsigned sizes[]={0,0,0x400000,0,0x2000,0x800,0x900000,0x800};
    for(unsigned i:{2,4,5,6,7}){ntr::g_region[i]=static_cast<uint8_t*>(std::calloc(1,sizes[i]));assert(ntr::g_region[i]);}
    constexpr unsigned regs=0x04001000,display=0x11b13; // BG0, BG1, BG3 (extended affine), OBJ
    word(regs,display);half(regs+8,0x1800);half(regs+10,0x1901);half(regs+14,0x1f12);
    for(unsigned i=0;i<256;++i){half(0x05000400+i*2,(i*197+31)&32767);half(0x05000600+i*2,(i*311+157)&32767);}
    auto* chars=static_cast<uint8_t*>(ntr::host_ptr(0x06200000));
    for(unsigned i=0;i<32768;++i)chars[i]=i%5?uint8_t(i*13+i/8):0;
    auto* affine=static_cast<uint8_t*>(ntr::host_ptr(0x06210000));
    for(unsigned i=0;i<65536;++i)affine[i]=i%7?uint8_t(i*19+i/64):0;
    for(unsigned i=0;i<1024;++i){half(0x0620c000+i*2,((i%3)?(i%127+1):0)|((i&3)<<12));half(0x0620c800+i*2,((i%5)?0:(i%63+1)));}
    for(unsigned i=0;i<256;++i)half(0x0620f800+i*2,(i*7)%1024);
    auto* obj=static_cast<uint8_t*>(ntr::host_ptr(0x06600000));
    for(unsigned i=0;i<0x20000;++i)obj[i]=uint8_t(i%5?i*17+i/32:0);
    for(unsigned i=0;i<128;++i)half(0x07000400+i*8,0x200);
    // Eight plain sprites (the map's icons) and one rotated (the arrow).
    auto sprites=[&](unsigned k,bool semi){
        for(unsigned i=8;i<16;++i){
            half(0x07000400+i*8,((20+(i-8)*11+k*5)&0xff)|0x2000|((semi&&(i&1))?0x400:0));
            half(0x07000402+i*8,(((i-8)*27+k*13)&0x1ff)|0x4000);
            half(0x07000404+i*8,i*2|((i%3)<<10));
        }
        half(0x07000440,0x2100|20);half(0x07000406,212);half(0x0700040e,83);half(0x07000416,unsigned(-83));half(0x0700041e,212);
    };
    static ntr::Framebuffer buffers[2],behind[2],zero,reference_real,reference_all;
    unsigned cases=0,admitted_cases=0,refused_cases=0,approximate_cases=0,worst=0,layered_cases=0;
    unsigned long long pixels=0,approximate_pixels=0;
    auto reference=[&](unsigned bldcnt,ntr::Framebuffer& out){
        half(regs+0x50,bldcnt);
        const auto view=ntr::ppu_prepare_candidates_cached(ntr::ENGINE_B);
        ntr::ppu_compose_candidates(view,zero,out,false);
    };
    // mode 2/3, factor, first targets; layered: BG0/BG1 as GPU text layers.
    auto tone_case=[&](unsigned k,unsigned mode,unsigned evy,unsigned targets,bool layered,bool semi,uint32_t expect_refusal){
        ntr::Framebuffer& fg=buffers[k&1];ntr::Framebuffer* back=layered?&behind[k&1]:nullptr;
        sprites(k,semi);
        half(regs+10,layered?0x1900:0x1901);half(regs+0x52,0);half(regs+0x54,evy);
        const int move=int(k%16)-8;
        word(regs+0x38,unsigned(move*431));word(regs+0x3c,unsigned(move*-719));
        half(regs+0x30,unsigned(256+move*3));half(regs+0x32,7u);half(regs+0x34,unsigned(-7));half(regs+0x36,unsigned(256+move*3));
        half(regs+0x10,k*3);half(regs+0x16,k*5);
        // The map as it was just before the effect (pause entry): the raster
        // must survive the effect without a rebuild.
        half(regs+0x50,0);ntr::PpuGpuAffineLayer before{};
        for(unsigned pass=0;pass<2;++pass)assert(ntr::ppu_prepare_native_affine(ntr::ENGINE_B,fg,before,back));
        const unsigned bldcnt=(mode<<6)|targets;
        half(regs+0x50,bldcnt);ntr::PpuGpuAffineLayer layer{};
        const bool admitted=ntr::ppu_prepare_native_affine(ntr::ENGINE_B,fg,layer,back);
        ++cases;
        if(expect_refusal){
            if(admitted||ntr::ppu_native_affine_refusal()!=expect_refusal){
                std::fprintf(stderr,"case=%u bldcnt=%04x: admitted=%u refusal=%x, expected refusal %x\n",k,bldcnt,unsigned(admitted),
                    unsigned(ntr::ppu_native_affine_refusal()),unsigned(expect_refusal));std::abort();}
            ++refused_cases;return;
        }
        if(!admitted){std::fprintf(stderr,"case=%u bldcnt=%04x refused (bits %x)\n",k,bldcnt,unsigned(ntr::ppu_native_affine_refusal()));std::abort();}
        if(layer.raster!=before.raster||layer.raster_generation!=before.raster_generation){
            std::fprintf(stderr,"case=%u: the brightness effect rebuilt the map raster\n",k);std::abort();}
        int brightness=0;bool approximate=false;
        assert(ntr::ppu_native_affine_tone(brightness,approximate));
        const int expected=mode==2?int(std::min(evy,16u)):-int(std::min(evy,16u));
        if(brightness!=expected){std::fprintf(stderr,"case=%u: tone %d, expected %d\n",k,brightness,expected);std::abort();}
        const bool obj_targeted=(targets&0x10)!=0;
        // Approximate only when shown OBJ are left out of the targets (none
        // may be on screen at some positions).
        if(approximate&&obj_targeted){std::fprintf(stderr,"case=%u: approximate with OBJ targeted\n",k);std::abort();}
        if(layer.text_count)++layered_cases;
        reference(bldcnt,reference_real);
        reference(bldcnt|0x10,reference_all); // the same effect with OBJ as first targets
        half(regs+0x50,bldcnt);
        unsigned case_approx=0;
        for(unsigned y=0;y<192;++y)for(unsigned x=0;x<256;++x){
            int sx=(layer.ref_x+int(x)*layer.pa+int(y)*layer.pb)>>8,sy=(layer.ref_y+int(x)*layer.pc+int(y)*layer.pd)>>8;
            if(layer.wrap){sx&=layer.width-1;sy&=layer.height-1;}
            uint32_t pixel=0;
            if(unsigned(sx)<unsigned(layer.width)&&unsigned(sy)<unsigned(layer.height))pixel=layer.raster[unsigned(sy)*layer.width+unsigned(sx)];
            if(!(pixel>>24))pixel=layer.backdrop;
            if(layer.text_count){
                pixel=over(pixel,back->px[y][x]);
                for(unsigned t=0;t<layer.text_count;++t){const auto& text=layer.text[t];
                    pixel=over(pixel,text.raster[unsigned((int(y)+text.vofs)&(text.height-1))*unsigned(text.width)+unsigned((int(x)+text.hofs)&(text.width-1))]);}
            }
            pixel=over(pixel,fg.px[y][x]);
            uint32_t gpu=0xff000000u;
            for(unsigned s=0;s<24;s+=8)gpu|=ds2d::gpu_tone_channel((pixel>>s)&255u,brightness)<<s;
            // Everything (OBJ included) toned: within the GPU tone's rounding.
            const unsigned all=channel_diff(gpu,reference_all.px[y][x]);
            if(all>3u){std::fprintf(stderr,"case=%u pixel=%u,%u gpu=%08x cpu=%08x diff=%u\n",k,x,y,gpu,reference_all.px[y][x],all);std::abort();}
            worst=std::max(worst,all);
            // Against the real effect only OBJ pixels may differ (the tone
            // also covers them): exactly where the two CPU references differ.
            if(reference_real.px[y][x]!=reference_all.px[y][x])++case_approx;
            else if(channel_diff(gpu,reference_real.px[y][x])>3u){std::fprintf(stderr,"case=%u pixel=%u,%u non-OBJ difference\n",k,x,y);std::abort();}
        }
        if(obj_targeted&&case_approx){std::fprintf(stderr,"case=%u: OBJ targeted but %u pixels differ\n",k,case_approx);std::abort();}
        if(case_approx&&!approximate){std::fprintf(stderr,"case=%u: %u OBJ pixels differ, not reported approximate\n",k,case_approx);std::abort();}
        if(case_approx)++approximate_cases;
        approximate_pixels+=case_approx;pixels+=256*192;++admitted_cases;
    };
    unsigned k=0;
    for(unsigned evy:{1u,4u,7u,12u,16u,20u})for(unsigned mode:{2u,3u})for(bool layered:{false,true}){
        tone_case(k++,mode,evy,0x3f,layered,false,0);            // wipe: everything
        tone_case(k++,mode,evy,0x0b|0x20,layered,false,0);       // pause: shown BGs + backdrop, OBJ excluded
    }
    // Refusals: a shown BG left out, the backdrop left out, a semi-transparent OBJ.
    tone_case(k++,3,7,0x03|0x20,false,false,ds2d::refuse_tone_partial);
    tone_case(k++,3,7,0x0b,false,false,ds2d::refuse_tone_backdrop);
    tone_case(k++,3,7,0x2b,false,true,ds2d::refuse_tone_semi);
    // A refused effect leaves the next plain publication admitted.
    {half(regs+0x50,0);ntr::PpuGpuAffineLayer layer{};assert(ntr::ppu_prepare_native_affine(ntr::ENGINE_B,buffers[0],layer,nullptr));
     int b=1;bool a=true;assert(ntr::ppu_native_affine_tone(b,a)&&b==0&&!a&&ntr::ppu_native_affine_refusal()==0);}
    // Windows are still refused, with their reason.
    {word(regs,display|0x2000);ntr::PpuGpuAffineLayer layer{};assert(!ntr::ppu_prepare_native_affine(ntr::ENGINE_B,buffers[0],layer,nullptr));
     assert(ntr::ppu_native_affine_refusal()==ds2d::refuse_display);word(regs,display);}
    if(!layered_cases||!approximate_cases){std::fprintf(stderr,"layered=%u approximate=%u: a case class was not exercised\n",layered_cases,approximate_cases);std::abort();}
    // Runtime combination with master brightness.
    {int out=0;
     assert(ds2d::combine_master(0,-5,out)&&out==-5);assert(ds2d::combine_master(-7,0,out)&&out==-7);
     assert(ds2d::combine_master(-16,-3,out)&&out==-16);assert(ds2d::combine_master(-8,-8,out)&&out==-12);
     assert(!ds2d::combine_master(-7,4,out)&&out==4);}
    std::printf("PASS: %u tone publications (%u admitted, %u with GPU text layers, %u refused), %llu pixels within 3/255 (worst %u), "
                "%llu OBJ pixels toned approximately in %u pause cases\n",
        cases,admitted_cases,layered_cases,refused_cases,pixels,worst,approximate_pixels,approximate_cases);
    for(unsigned i:{2,4,5,6,7})std::free(ntr::g_region[i]);
}
