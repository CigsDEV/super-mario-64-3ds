// BUILD174 title logo: the picture for the title's top-screen canvas (bank
// 5206), its in-memory canvas rewrite (canvas_picture.hpp) on an independently
// authored canvas bank, and the boot loading-screen pixels.
#include "title_logo.hpp"
#include "title_logo_3ds.hpp"
#include "canvas_catalog.hpp"
#include "canvas_picture.hpp"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {
using namespace sm64ds::render;
void put(std::vector<std::uint8_t>& b,std::size_t at,std::uint32_t v){for(int i=0;i<4;++i)b[at+i]=std::uint8_t(v>>(8*i));}
void putf(std::vector<std::uint8_t>& b,std::size_t at,float f){std::uint32_t v;std::memcpy(&v,&f,4);put(b,at,v);}
constexpr unsigned kQuads=3,kImageW=64,kImageH=32,kParts=3;
constexpr std::uint8_t kFill=0x5a;
const std::array<std::uint8_t,32> kIdentity{1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32};

// A prepared-canvas-shaped bank: two meshes of three tile quads, one RGBA8
// atlas, one alpha material, three parts (two share mesh 0).
std::vector<std::uint8_t> canvas_bank() {
    const unsigned vb=kQuads*4*24,ib=kQuads*6*2;
    const unsigned meshes=128,images=meshes+2*32,materials=images+32,parts=materials+64;
    const unsigned mesh0=(parts+kParts*32+127)&~127u,index0=mesh0+vb,mesh1=(index0+ib+3)&~3u,index1=mesh1+vb;
    const unsigned image=(index1+ib+127)&~127u,size=image+kImageW*kImageH*4;
    std::vector<std::uint8_t> b(size,0);
    std::memcpy(b.data(),"SM64NMD2",8);
    for(auto [at,v]:{std::pair<unsigned,unsigned>{8,2},{12,size},{16,2},{20,1},{24,1},{28,kParts},
                     {32,meshes},{36,images},{40,materials},{44,parts},{48,1}})put(b,at,v);
    std::memcpy(b.data()+56,kIdentity.data(),32);
    const unsigned vertex[2]={mesh0,mesh1},index[2]={index0,index1};
    for(unsigned m=0;m<2;++m){
        put(b,meshes+m*32,vertex[m]);put(b,meshes+m*32+4,vb);put(b,meshes+m*32+8,index[m]);put(b,meshes+m*32+12,ib);
        for(unsigned q=0;q<kQuads;++q){
            const float x=float(q+m)/32,y=2.f/32;
            const float corner[4][2]={{0,0},{1,0},{1,1},{0,1}};
            for(unsigned c=0;c<4;++c){const auto at=vertex[m]+(q*4+c)*24;
                putf(b,at,x+corner[c][0]/32);putf(b,at+4,y+corner[c][1]/32);putf(b,at+8,0);
                putf(b,at+12,(float(q*8)+corner[c][0]*8)/kImageW);putf(b,at+16,corner[c][1]*8/kImageH);put(b,at+20,0xffffffffu);}
            const std::uint16_t order[6]={0,1,2,0,2,3};
            for(unsigned i=0;i<6;++i){const auto v=std::uint16_t(q*4+order[i]);b[index[m]+(q*6+i)*2]=std::uint8_t(v);b[index[m]+(q*6+i)*2+1]=std::uint8_t(v>>8);}
        }
    }
    put(b,images,image);put(b,images+4,kImageW*kImageH*4);put(b,images+8,kImageW);put(b,images+12,kImageH);
    put(b,materials,0);put(b,materials+4,1); // texture 0, alpha blend, no cull/depth, clamp
    for(auto [at,f]:{std::pair<unsigned,float>{20,1.f},{36,1.f}})putf(b,materials+at,f);
    put(b,materials+44,0xffffffffu);
    for(unsigned p=0;p<kParts;++p){put(b,parts+p*32,p==1?1:0);put(b,parts+p*32+16,kQuads*6);}
    std::memset(b.data()+image,kFill,kImageW*kImageH*4);
    put(b,52,ModelBank::checksum(b.data(),b.size()));
    return b;
}
// Reference layout (tools/native_renderer/bank.py tiled_rgba8): texel (x,y)
// from the top, bottom-row-first 8x8 tiles, Morton inside, bytes A,B,G,R.
std::uint32_t texel(const ModelBank::Image& image,unsigned x,unsigned y) {
    const unsigned gy=image.height-1-y;unsigned morton=0;
    for(unsigned bit=0;bit<3;++bit)morton|=((x>>bit)&1u)<<(bit*2)|((gy>>bit)&1u)<<(bit*2+1);
    const auto* p=image.data+(((gy/8)*(image.width/8)+x/8)*64+morton)*4;
    return std::uint32_t(p[3])<<24|std::uint32_t(p[2])<<16|std::uint32_t(p[1])<<8|p[0];
}
float word(const std::uint8_t* p){float f;std::memcpy(&f,p,4);return f;}
}

int main() {
    // The supplied picture: canvas 5206 only, in the original sheet framing.
    unsigned g[6]={};
    assert(!sm64ds_canvas_picture(5207,g)&&!sm64ds_canvas_picture(5206,nullptr));
    const std::uint32_t* logo=sm64ds_canvas_picture(5206,g);
    assert(logo==title_logo_3ds::rgba);
    assert(g[0]==240&&g[1]==128&&g[2]==8&&g[3]==16&&g[4]==256&&g[5]==256);
    unsigned visible=0,left=240,right=0,top=128,bottom=0;
    for(unsigned y=0;y<128;++y)for(unsigned x=0;x<240;++x){const auto c=logo[y*240+x];
        if(!(c&255)){assert(!c);continue;}  // invisible texels carry no colour
        ++visible;left=x<left?x:left;right=x>right?x:right;top=y<top?y:top;bottom=y>bottom?y:bottom;}
    assert(visible>15000&&left>=3&&right<=238&&top>=5&&bottom<=121); // the original ink box

    // Refusals write nothing.
    const std::uint32_t pattern_source[16*8]={};
    for(const CanvasPicture bad:{CanvasPicture{pattern_source,65,8,0,0,256,256},   // wider than the atlas
                                 CanvasPicture{pattern_source,16,8,250,0,256,256},  // outside the canvas
                                 CanvasPicture{nullptr,16,8,0,0,256,256},
                                 CanvasPicture{pattern_source,16,8,0,0,0,256}}){
        auto bytes=canvas_bank();const auto before=bytes;ModelBank bank;
        assert(ModelBank::open(bytes.data(),bytes.size(),bank)==Error::none);
        assert(replace_canvas_picture(bank,bad)==Error::invalid_data&&bytes==before);
    }

    // One picture quad per mesh, the atlas corner rewritten, the rest intact.
    std::uint32_t pattern[16*8];
    for(unsigned i=0;i<16*8;++i)pattern[i]=0x10203000u+i;
    auto bytes=canvas_bank();ModelBank bank;
    assert(ModelBank::open(bytes.data(),bytes.size(),bank)==Error::none);
    assert(replace_canvas_picture(bank,{pattern,16,8,8,16,256,256})==Error::none);
    const CanvasBinding binding{7,kIdentity,kParts,1};
    assert(validate(bank,binding)==Error::none); // still a valid canvas for the renderer
    const auto image=bank.image(0);
    const std::uint32_t fill=0x5a5a5a5au;
    for(unsigned y=0;y<kImageH;++y)for(unsigned x=0;x<kImageW;++x){
        const auto got=texel(image,x,y);
        if(x<16&&y<8)assert(got==pattern[y*16+x]);
        else if(x<=16&&y<=8)assert(got==0);    // transparent guard row and column
        else assert(got==fill);
    }
    for(unsigned m=0;m<bank.meshes();++m){const auto mesh=bank.mesh(m);
        const float expect[4][4]={{8.f/256,16.f/256,0,0},{24.f/256,16.f/256,16,0},{24.f/256,24.f/256,16,8},{8.f/256,24.f/256,0,8}};
        for(unsigned c=0;c<4;++c){const auto* v=mesh.vertices+c*24;
            assert(word(v)==expect[c][0]&&word(v+4)==expect[c][1]&&word(v+8)==0);
            assert(word(v+12)==(expect[c][2]+1.f/64)/kImageW&&word(v+16)==(expect[c][3]+1.f/64)/kImageH);
            assert(v[20]==255&&v[21]==255&&v[22]==255&&v[23]==255);
        }
        const std::uint16_t first[6]={0,1,2,0,2,3};
        for(unsigned i=0;i<mesh.index_bytes/2;++i)assert((mesh.indices[i*2]|mesh.indices[i*2+1]<<8)==(i<6?first[i]:0));
    }
    for(unsigned p=0;p<kParts;++p)assert(bank.has_distinct_index_triangle(p));

    // Boot loading screen: A1R5G5B5 of the opaque half of the alpha range.
    const std::uint16_t* pixels=title_logo::loading_pixels();
    unsigned opaque=0;
    for(unsigned i=0;i<240*128;++i){const auto c=title_logo_3ds::rgba[i];
        if((c&255)<128){assert(pixels[i]==0);continue;}
        ++opaque;assert(pixels[i]==(0x8000|(c>>27&31)<<10|(c>>19&31)<<5|(c>>11&31)));}
    assert(opaque>15000);
    return 0;
}
