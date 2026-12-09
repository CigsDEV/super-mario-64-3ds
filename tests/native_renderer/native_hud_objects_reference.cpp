// BUILD165: the top screen's in-game HUD as GPU quads (ds2d_hud.hpp +
// ds2d::ObjCellAtlas + SceneRenderer::draw_hud). For every admitted engine A
// state the two 2x planes the GPU draws (modelled at the target's pixel
// centres, DS positions .25/.75: nearest sampling, alpha test, opaque texels)
// must equal the nearest 2x copies of the CPU bridge planes the worker builds
// from the PPU (ppu_compose_2d_base, bridge_policy::compose_foreground) pixel
// for pixel, with the same widescreen flags, and so must their composites
// over synthetic geometry. Refused states keep the CPU planes and must name
// their reason. This proves admission, conversion, atlas, UV, order and the
// target's row mapping; not PICA rasterization itself.
#include "ntr/ppu.h"
#include "ntr/mmio.h"
#include "ntr/vram_bus.h"
#include "platform/3ds/native_renderer/ds2d_hud.hpp"
#include "platform/3ds/native_renderer/ds2d_textures.hpp"
#include "bridge_composition.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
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
using sm64ds::render::AffineObject;
namespace bp=sm64ds::render::bridge_policy;

static void half(unsigned a,unsigned v){auto h=uint16_t(v);std::memcpy(ntr::host_ptr(a),&h,2);}
static void word(unsigned a,unsigned v){std::memcpy(ntr::host_ptr(a),&v,4);}
static unsigned rd16(unsigned a){uint16_t h;std::memcpy(&h,ntr::host_ptr(a),2);return h;}
static uint32_t over(uint32_t pixel,uint32_t top){
    const unsigned a=top>>24;if(!a)return pixel;if(a==255u)return top;
    uint32_t out=0xff000000u;
    for(unsigned s=0;s<24;s+=8){const unsigned f=(top>>s)&255u,b=(pixel>>s)&255u;out|=((f*a+b*(255u-a)+127u)/255u)<<s;}
    return out;
}
static unsigned random_state=0x165u;
static unsigned rnd(){random_state=random_state*1664525u+1013904223u;return random_state>>8;}

// The worker's CPU bridge (game_runtime.cpp compose_bridge, a full compose).
struct CpuBridge {ntr::Framebuffer back,front;bool extend_back=false,extend_front=false,front_any=false;};
static bool uniform_edges(const ntr::Framebuffer& f){
    for(unsigned y=0;y<192;++y){const auto l=f.px[y][0],r=f.px[y][255];
        for(unsigned x=1;x<8;++x)if(f.px[y][x]!=l||f.px[y][255-x]!=r)return false;}
    return true;
}
static void cpu_bridge(CpuBridge& out){
    const auto a=ntr::ppu_prepare_candidates_cached(ntr::ENGINE_A);
    ntr::ppu_compose_2d_base(a,out.back);
    const auto* window=a.state.has_windows?a.window_mask():nullptr;
    const auto* obj_alpha=a.state.has_obj_alpha?a.front_obj_alpha():nullptr;
    out.front_any=false;
    for(unsigned y=0;y<192;++y){const unsigned i=y*256;
        const bp::ForegroundPlanes planes{&a.front.px[0][0]+i,&out.back.px[0][0]+i,a.front_layer()+i,a.front_priority()+i,
            a.back_layer()+i,a.back_priority()+i,window?window+i:nullptr,obj_alpha?obj_alpha+i:nullptr};
        out.front_any|=bp::compose_foreground(planes,&out.front.px[0][0]+i,256,a.state.geometry_priority,a.state.blend,a.state.alpha,a.state.brightness);
    }
    assert(!a.state.window_cut);
    out.extend_back=uniform_edges(out.back);out.extend_front=uniform_edges(out.front);
    if(!out.extend_front){out.extend_front=true;
        for(unsigned y=0;y<192&&out.extend_front;++y)for(unsigned x:{0u,255u})
            if(!bp::geometry_effect_edge(out.front.px[y][x],window?window[y*256+x]:63,a.state.blend,a.state.brightness))out.extend_front=false;}
}

// The GPU's two targets (draw_hud): 512x384, DS position ((i+.5)/2,(j+.5)/2).
static uint32_t back2x[384][512],front2x[384][512];
static void gpu_planes(const AffineObject* o,unsigned count,const uint32_t* atlas,unsigned atlas_height,uint32_t backdrop){
    for(auto& row:back2x)std::fill(std::begin(row),std::end(row),backdrop|0xff000000u);
    for(auto& row:front2x)std::fill(std::begin(row),std::end(row),0u);
    for(unsigned k=0;k<count;++k){const auto& q=o[k];
        for(int j=std::max(0,2*q.y);j<std::min(384,2*(q.y+int(q.h)));++j)
            for(int i=std::max(0,2*q.x);i<std::min(512,2*(q.x+int(q.w)));++i){
                const auto texel=ds2d::hud_texel(q,(i+.5)/2-q.x,(j+.5)/2-q.y,atlas,256,atlas_height);
                const unsigned alpha=texel>>24;
                assert(alpha==0||alpha==255);   // admitted texels: no blend
                if(!alpha)continue;
                back2x[j][i]=texel;front2x[j][i]=texel;
            }
    }
}

// Engine A inputs.
static constexpr unsigned kDisp=0x04000000,kOam=0x07000000,kVram=0x06400000;
static void clear_oam(){for(unsigned i=0;i<128;++i){half(kOam+i*8,0x200);half(kOam+i*8+2,0);half(kOam+i*8+4,0);half(kOam+i*8+6,0);}}
static void sprite(unsigned i,int x,int y,unsigned shape,unsigned size,unsigned tile,unsigned pal,unsigned prio,unsigned extra0=0,unsigned extra1=0){
    half(kOam+i*8,(unsigned(y)&0xffu)|(shape<<14)|extra0);
    half(kOam+i*8+2,(unsigned(x)&0x1ffu)|(size<<14)|extra1);
    half(kOam+i*8+4,(tile&0x3ffu)|(prio<<10)|(pal<<12));
}
static void affine_group(unsigned g,int pa,int pb,int pc,int pd){
    half(kOam+(g*4+0)*8+6,unsigned(pa));half(kOam+(g*4+1)*8+6,unsigned(pb));half(kOam+(g*4+2)*8+6,unsigned(pc));half(kOam+(g*4+3)*8+6,unsigned(pd));
}
static void palettes(unsigned seed){
    for(unsigned i=0;i<256;++i){half(0x05000000+i*2,(i*197+31+seed*7)&32767);half(0x05000200+i*2,(i*311+157+seed*13)&32767);}
}
static void tiles(unsigned seed){
    auto* obj=static_cast<uint8_t*>(ntr::host_ptr(kVram));
    for(unsigned i=0;i<0x40000;++i)obj[i]=uint8_t(i%7?i*17+i/32+seed*3:0);
}

struct Totals {unsigned cases=0,admitted=0,refused=0,quads=0,affine=0,c256=0,flips=0,edge_back=0,edge_front=0;unsigned long long pixels=0,sprite_pixels=0;} n;
static ds2d::ObjCellAtlas* atlas;
static ds2d::HudScratch scratch;
static AffineObject quads[128];static unsigned quad_count=0;
static ntr::Framebuffer geometry_source;
// The GPU's atlas texture as upload_hud keeps it: whole on a new epoch,
// then only ds2d::hud_upload_rows of each new generation.
struct GpuAtlas {std::vector<uint32_t> texels;unsigned epoch=~0u,height=0,rows=0;uint64_t generation=0;
    unsigned rows_epoch=~0u,cell_rows=0,slack=0;unsigned full=0,partial=0;unsigned long long bytes=0;} gpu_atlas;
static void upload_atlas(unsigned count){
    auto& g=gpu_atlas;
    if(g.rows_epoch!=atlas->epoch()){g.rows_epoch=atlas->epoch();g.cell_rows=g.slack=0;}
    if(!count)return;
    ds2d::hud_cell_rows(quads,count,atlas->height(),g.cell_rows,g.slack);
    if(g.generation==atlas->generation()&&g.epoch==atlas->epoch())return;
    unsigned first=0,last=0;
    if(g.epoch==atlas->epoch()&&g.height==atlas->height()&&ds2d::hud_upload_rows(g.rows,g.cell_rows,g.slack,g.height,first,last)){
        std::copy(atlas->pixels()+first*256,atlas->pixels()+last*256,g.texels.begin()+first*256);++g.partial;g.bytes+=(last-first)*1024ull;
    }else{g.texels.assign(atlas->pixels(),atlas->pixels()+256*atlas->height());g.epoch=atlas->epoch();g.height=atlas->height();++g.full;g.bytes+=g.texels.size()*4ull;}
    g.generation=atlas->generation();g.rows=g.cell_rows;
}

// One state: the HUD path's refusal, or its planes equal to the CPU bridge.
static uint32_t check(const char* name,uint32_t expect_refusal=0,bool may_reset=true){
    ++n.cases;
    const ds2d::HudRegisters regs{uint32_t(ntr::io_read(kDisp,4)),uint16_t(rd16(0x04000008)),uint16_t(rd16(0x04000050))};
    ds2d::ObjFrame frame;
    uint32_t refusal=ds2d::hud_admit(regs,static_cast<const uint8_t*>(ntr::host_ptr(kOam)),static_cast<const uint8_t*>(ntr::host_ptr(kVram)),
        static_cast<const uint16_t*>(ntr::host_ptr(0x05000200)),scratch,frame);
    unsigned count=0;
    if(!refusal){uint32_t object=0;
        if(!atlas->place(frame,quads,count,object,may_reset))refusal=ds2d::hud_receipt(ds2d::hud_objects,object)&~ds2d::kHudCpu;}
    if(refusal!=expect_refusal){std::printf("FAIL %s: refusal %08x, expected %08x\n",name,refusal,expect_refusal);std::exit(1);}
    quad_count=count;
    if(refusal){++n.refused;return refusal;}
    ++n.admitted;n.quads+=count;
    CpuBridge cpu;cpu_bridge(cpu);
    const uint32_t backdrop=ds2d::argb(uint16_t(rd16(0x05000000)));
    upload_atlas(count);
    gpu_planes(quads,count,gpu_atlas.texels.data(),gpu_atlas.height,backdrop);
    for(unsigned j=0;j<384;++j)for(unsigned i=0;i<512;++i){
        const uint32_t b=cpu.back.px[j/2][i/2]|0xff000000u,f=cpu.front.px[j/2][i/2];
        if(back2x[j][i]!=b||front2x[j][i]!=f){
            std::printf("FAIL %s: target pixel (%u,%u) DS (%u,%u): back gpu %08x cpu %08x, front gpu %08x cpu %08x\n",name,i,j,i/2,j/2,
                back2x[j][i],b,front2x[j][i],f);
            for(unsigned k=0;k<frame.count;++k){const unsigned e=frame.drawn[k];
                std::printf("  oam %u: %04x %04x %04x -> %04x %04x\n",e,rd16(kOam+e*8),rd16(kOam+e*8+2),rd16(kOam+e*8+4),
                    scratch.oam[e*8]|(scratch.oam[e*8+1]<<8),scratch.oam[e*8+2]|(scratch.oam[e*8+3]<<8));}
            for(unsigned k=0;k<count;++k)std::printf("  quad %u: %d,%d %ux%u\n",k,quads[k].x,quads[k].y,quads[k].w,quads[k].h);
            std::exit(1);}
        // The compositor: back plane, geometry over it, front plane over both.
        const uint32_t g=geometry_source.px[j%192][i%256];
        if(over(over(back2x[j][i],g),front2x[j][i])!=over(over(b,g),f)){std::printf("FAIL %s: composite (%u,%u)\n",name,i,j);std::exit(1);}
        n.pixels+=2;n.sprite_pixels+=f!=0;
    }
    // The front layer is composed iff the CPU had foreground (or the HUD sprites).
    if(cpu.front_any&&!count){std::printf("FAIL %s: CPU foreground without quads\n",name);std::exit(1);}
    const auto edges=ds2d::hud_edges(quads,count,atlas->pixels(),atlas->width,atlas->height(),backdrop);
    if(edges.back!=cpu.extend_back||edges.front!=cpu.extend_front){
        std::printf("FAIL %s: edges gpu back=%d front=%d cpu back=%d front=%d\n",name,edges.back,edges.front,cpu.extend_back,cpu.extend_front);std::exit(1);}
    n.edge_back+=edges.back;n.edge_front+=edges.front;
    return 0;
}

// The SM64DS top HUD (dMeter_c): coin counter at the right edge, the power
// meter's identity-affine double-size pieces (palette rows 2-5), red coins.
static void hud_scene(unsigned k,unsigned coins,unsigned meter){
    clear_oam();
    const unsigned one_d=(k&1)?0x10u:0u,boundary=(k%3)<<20;
    word(kDisp,0x00011108u|one_d|boundary|((k&4)?3u:0u));      // display 1, 3D BG0, OBJ (BG mode 0 or 3)
    half(0x04000008,0x0002|((k&8)?1u:0u));                     // BG0 priority 2 or 3
    half(0x04000050,0);
    // Coin icon and digits, right aligned at 0xf0 (the last at the edge).
    unsigned slot=0;int x=0xf0;
    for(unsigned d=0;d<3;++d,x-=16){sprite(slot++,x,(k&2)?2:10,0,1,40+((coins>>(d*4))&15)*4,1,1);}
    sprite(slot++,x,2,0,1,20,1,0);
    // The meter: Fix12 scale 1, no rotation (group 0), double size.
    affine_group(0,256,0,0,256);
    const unsigned pieces[][2]={{1,2},{1,1},{1,0},{2,0},{0,1},{0,2},{2,1}}; // 32x16 32x8 16x8 8x16 16x16 32x32 8x32
    for(unsigned p=0;p<7;++p){
        const int px=96+int(p%4)*12-int(meter%5),py=8+int(p/4)*20+int((meter>>3)%3);
        sprite(slot++,px-int(8),py-int(4),pieces[p][0],pieces[p][1],100+p*16+meter%3,2+(p+meter)%4,0,0x300u,0);
    }
    // A plain (non-double) identity-affine piece and a red coin with flips.
    sprite(slot++,200,40,0,1,180,3,1,0x100u,0);
    sprite(slot++,8,30,0,1,190,4,1,0,((k&1)?0x1000u:0u)|((k&2)?0x2000u:0u));
    n.affine+=8;n.flips+=1;
}

int main(){
    const unsigned sizes[]={0,0,0x400000,0,0x2000,0x800,0x900000,0x800};
    for(unsigned i:{2,4,5,6,7}){ntr::g_region[i]=static_cast<uint8_t*>(std::calloc(1,sizes[i]));assert(ntr::g_region[i]);}
    atlas=new ds2d::ObjCellAtlas;
    for(unsigned y=0;y<192;++y)for(unsigned x=0;x<256;++x){const unsigned r=rnd();
        geometry_source.px[y][x]=((r&3)==0?0u:(r&3)==1?0xff000000u:0x80000000u)|(r&0xffffffu);}
    // The target's row mapping: the expand pass (pose rows {0,-2,0,1}, uv
    // t' = .75-.75t over a mirrored base) puts DS row r at NDC 2r/192-1;
    // the HUD pose must put a quad's first row there too.
    for(int y:{-8,0,37,191}){AffineObject o;o.x=3;o.y=int16_t(y);o.w=16;o.h=8;
        const auto r=ds2d::hud_pose_rows(o);
        const double top=r[6]+r[7],bottom=r[5]+r[6]+r[7];                     // t=0 and t=1, s=0
        const double expand_t=1.0-.75*(y/192.0)/.75;                           // expand: t of DS row y
        const double expand_ndc=1-2*expand_t;
        assert(std::fabs(top-expand_ndc)<1e-6&&std::fabs(bottom-(2.0*(y+8)/192-1))<1e-6);
        assert(std::fabs(r[3]-(2.0*3/256-1))<1e-6&&std::fabs(r[0]-2.0*16/256)<1e-6);}

    // 1. The HUD through value, meter and mapping changes.
    for(unsigned k=0;k<48;++k){
        palettes(k/6);tiles(k/12);
        hud_scene(k,(k*37)%1000,k);
        char name[64];std::snprintf(name,sizeof name,"hud %u",k);check(name);
    }
    // 2. Blend states the path admits: BG0 as alpha first target (OBJ and
    //    backdrop second), brightness of BG1 only, alpha without targets.
    for(unsigned bld:{0x3f01u,0x1001u,0x0042u,0x00c2u,0x3f40u,0x0082u,0x0f41u}){
        palettes(3);tiles(1);hud_scene(5,0x123,7);half(0x04000050,bld);half(0x04000052,0x0a06);half(0x04000054,9);
        char name[64];std::snprintf(name,sizeof name,"blend %04x",bld);check(name);
    }
    // 3. Positions: off-screen, wrapped x (9 bit) and y (8 bit), every edge,
    //    256-colour sprites without extended palettes, 2D mapping.
    for(unsigned k=0;k<96;++k){
        palettes(k%5);tiles(k%3);clear_oam();
        word(kDisp,0x00011108u|((k&1)?0x10u:0u)|((k%4)<<20));half(0x04000008,0x0001);half(0x04000050,0);
        affine_group(1,256,0,0,256);
        for(unsigned i=0;i<12;++i){
            const unsigned shape=rnd()%3,size=rnd()%4;
            const int x=int(rnd()%512),y=int(rnd()%256);
            const bool c256=rnd()%4==0,aff=rnd()%3==0,dbl=aff&&(rnd()&1);
            unsigned extra0=(c256?0x2000u:0u)|(aff?0x100u:0u)|(dbl?0x200u:0u);
            unsigned extra1=aff?(1u<<9):((rnd()&1)?0x1000u:0u)|((rnd()&1)?0x2000u:0u);
            sprite(10+i,x,y,shape,size,rnd()%1024,rnd()%16,rnd()%2,extra0,extra1);
            n.c256+=c256;
        }
        char name[64];std::snprintf(name,sizeof name,"positions %u",k);check(name);
    }
    // 4. Atlas reuse: an unchanged HUD adds no cell and keeps its quads; a
    //    digit adds one; a palette row change adds the meter's cells again.
    {atlas->forget();palettes(1);tiles(0);hud_scene(0,0x111,0);check("reuse 0");
     const auto added=atlas->added;const auto generation=atlas->generation();AffineObject first[128];const unsigned first_count=quad_count;
     std::copy(quads,quads+first_count,first);
     check("reuse same");
     if(quad_count!=first_count){std::printf("FAIL reuse: quad count changed\n");return 1;}
     if(atlas->added!=added||atlas->generation()!=generation){std::printf("FAIL reuse: unchanged HUD added cells\n");return 1;}
     for(unsigned k=0;k<first_count;++k)if(first[k].x!=quads[k].x||first[k].uv!=quads[k].uv){std::printf("FAIL reuse: quads moved\n");return 1;}
     hud_scene(0,0x112,0);check("reuse digit");
     if(atlas->added!=added+1){std::printf("FAIL reuse: a new digit added %llu cells\n",(unsigned long long)(atlas->added-added));return 1;}
     const auto before_palette=atlas->added;
     for(unsigned c=0;c<16;++c)half(0x05000200+(3*16+c)*2,(c*1111+5)&32767); // LoadOBJPltt row 3
     check("reuse palette");
     if(atlas->added==before_palette){std::printf("FAIL reuse: palette row change kept stale cells\n");return 1;}
     // A full atlas without may_reset refuses (obj_atlas): the CPU planes keep it.
     unsigned refused_full=0;
     for(unsigned k=0;k<40;++k){palettes(100+k);tiles(50+k);hud_scene(k,k*7,k);
         char name[64];std::snprintf(name,sizeof name,"fill %u",k);
         const ds2d::HudRegisters regs{uint32_t(ntr::io_read(kDisp,4)),uint16_t(rd16(0x04000008)),0};ds2d::ObjFrame frame;
         assert(!ds2d::hud_admit(regs,static_cast<const uint8_t*>(ntr::host_ptr(kOam)),static_cast<const uint8_t*>(ntr::host_ptr(kVram)),
             static_cast<const uint16_t*>(ntr::host_ptr(0x05000200)),scratch,frame));
         unsigned count=0;uint32_t object=0;
         if(!atlas->place(frame,quads,count,object,false)){assert(object==ds2d::obj_atlas);++refused_full;
             check(name,0,true);}  // the next image may reset: a new epoch, exact again
         else check(name,0,false);
     }
     if(!refused_full||!atlas->resets){std::printf("FAIL reuse: the atlas never filled\n");return 1;}
    }
    // 5. Refusals (the CPU planes stay; the receipt names why).
    auto base=[&]{palettes(2);tiles(2);hud_scene(3,0x456,4);};
    base();sprite(60,100,100,0,1,5,1,3);check("prio behind 3D",ds2d::hud_priority);
    base();half(0x04000008,0x0000);check("BG0 priority 0 under meter",ds2d::hud_priority);
    base();word(kDisp,0x00013108u);check("window 0",ds2d::hud_display);
    base();word(kDisp,0x00011308u);check("BG1 shown",ds2d::hud_display);
    base();word(kDisp,0x00011188u);check("forced blank",ds2d::hud_display);
    base();word(kDisp,0x00011100u);check("BG0 2D",ds2d::hud_display);
    base();word(kDisp,0x00021108u);check("display mode 2",ds2d::hud_display);
    base();half(0x04000050,0x00a1);check("BG0 brightness",ds2d::hud_effects);
    base();half(0x04000050,0x0050);check("OBJ alpha first",ds2d::hud_effects);
    base();half(0x04000050,0x0060);check("backdrop alpha first",ds2d::hud_effects);
    base();half(0x04000050,0x00d0);check("OBJ darkening",ds2d::hud_effects);
    base();sprite(61,50,50,0,1,7,2,0,0x400u);check("semi OBJ",ds2d::hud_objects|(((ds2d::obj_semi>>9)&31u)<<24));
    base();sprite(61,50,50,0,1,7,2,0,0xc00u);check("bitmap OBJ",ds2d::hud_objects|(((ds2d::obj_unsupported>>9)&31u)<<24));
    base();word(kDisp,0x80011118u);sprite(61,50,50,0,1,7,2,0,0x2000u);check("extended palette",ds2d::hud_objects|(((ds2d::obj_unsupported>>9)&31u)<<24));
    base();affine_group(0,300,0,0,256);check("scaled meter",ds2d::hud_affine);
    base();affine_group(0,256,40,-40,256);check("rotated meter",ds2d::hud_affine);
    // A magnified sprite whose centred cell lies off-screen still draws in its box.
    base();affine_group(2,128,0,0,128);sprite(64,-56,50,0,2,5,1,0,0x300u,2u<<9);check("magnified at the edge",ds2d::hud_affine);
    // An identity double-size sprite whose cell lies off-screen draws nothing.
    base();affine_group(2,256,0,0,256);sprite(64,-56,50,0,2,5,1,3,0x300u,2u<<9);check("identity cell off-screen");
    // An OBJ-window sprite is not drawn (windows off): admitted, and exact.
    base();sprite(62,30,30,0,2,9,1,0,0x800u);check("OBJ window sprite ignored");
    // Hidden sprites behind 3D are not read.
    base();sprite(63,300,100,0,1,5,1,3);check("off-screen behind 3D");
    std::printf("PASS: %u states (%u admitted, %u refused), %u quads (%u affine pieces, %u flipped, %u 256-colour), "
        "%llu plane pixels, %llu sprite pixels, edges back=%u front=%u, atlas cells=%u added=%llu resets=%llu\n",
        n.cases,n.admitted,n.refused,n.quads,n.affine,n.flips,n.c256,n.pixels,n.sprite_pixels,n.edge_back,n.edge_front,
        atlas->cells(),(unsigned long long)atlas->added,(unsigned long long)atlas->resets);
    std::printf("atlas uploads: %u whole, %u rows only, %llu KiB\n",gpu_atlas.full,gpu_atlas.partial,gpu_atlas.bytes/1024);
    if(!gpu_atlas.partial){std::printf("FAIL: no partial atlas upload exercised\n");return 1;}
    return 0;
}
