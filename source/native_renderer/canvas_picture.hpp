#pragma once
// BUILD174: a replacement picture for one prepared canvas (the 3DS title logo
// in place of the original one on the title's top screen, bank 5206).
//
// Applied to the borrowed file bytes of a bank that ModelBank::open has
// already checked (its checksum covers the original file), before validate()
// and upload. The picture goes to the top-left corner of image 0 and every
// mesh draws it as its first quad at (x,y) of a canvas_width x canvas_height
// canvas; every other triangle collapses onto vertex 0, so no original tile
// is drawn. Nothing is written unless the whole bank has this shape.
#include "model_bank.hpp"
#include <cstring>

namespace sm64ds::render {
struct CanvasPicture {
    const std::uint32_t* rgba=nullptr; // 0xRRGGBBAA, straight alpha, row-major from the top
    unsigned width=0,height=0,x=0,y=0,canvas_width=0,canvas_height=0;
};

inline Error replace_canvas_picture(const ModelBank& bank,const CanvasPicture& p) noexcept {
    if(!bank||!p.rgba||!p.width||!p.height||!p.canvas_width||!p.canvas_height||
       p.x>p.canvas_width||p.width>p.canvas_width-p.x||p.y>p.canvas_height||p.height>p.canvas_height-p.y)
        return Error::invalid_data;
    if(bank.images()!=1||!bank.meshes())return Error::invalid_data;
    const auto image=bank.image(0);
    if(!image.data||image.width<p.width||image.height<p.height||image.width%8||image.height%8||
       image.bytes!=std::size_t(image.width)*image.height*4)return Error::invalid_data;
    for(unsigned i=0;i<bank.materials();++i)if(bank.surface(i).texture!=0)return Error::invalid_data;
    for(unsigned i=0;i<bank.meshes();++i){const auto m=bank.mesh(i);
        if(!m.vertices||!m.indices||m.normals||m.vertex_bytes<4*sizeof(Vertex)||m.vertex_bytes%sizeof(Vertex)||
           m.index_bytes<12||m.index_bytes%2)return Error::invalid_data;
    }
    for(unsigned i=0;i<bank.parts();++i){const auto part=bank.part(i);
        if(part.mesh>=bank.meshes()||part.first!=0||part.count<6)return Error::invalid_data;
    }
    // The atlas: bottom-row-first 8x8 tiles, Morton order inside a tile,
    // texel bytes A,B,G,R. One transparent texel row/column past the picture
    // keeps a filtered edge from reaching the original atlas content.
    auto* texels=const_cast<std::uint8_t*>(image.data);
    const auto put=[&](unsigned x,unsigned y,std::uint32_t c){
        const unsigned gy=image.height-1-y;
        const unsigned morton=(x&1)|((gy&1)<<1)|((x&2)<<1)|((gy&2)<<2)|((x&4)<<2)|((gy&4)<<3);
        auto* at=texels+((std::size_t(gy/8)*(image.width/8)+x/8)*64+morton)*4;
        at[0]=std::uint8_t(c);at[1]=std::uint8_t(c>>8);at[2]=std::uint8_t(c>>16);at[3]=std::uint8_t(c>>24);
    };
    for(unsigned y=0;y<p.height;++y)for(unsigned x=0;x<p.width;++x)put(x,y,p.rgba[std::size_t(y)*p.width+x]);
    if(p.width<image.width)for(unsigned y=0;y<p.height+(p.height<image.height);++y)put(p.width,y,0);
    if(p.height<image.height)for(unsigned x=0;x<p.width;++x)put(x,p.height,0);
    // Same corner order and 1/64-texel bias as the prepared canvases.
    const float left=float(p.x)/float(p.canvas_width),top=float(p.y)/float(p.canvas_height);
    const float right=float(p.x+p.width)/float(p.canvas_width),bottom=float(p.y+p.height)/float(p.canvas_height);
    const float bias=1.f/64,u1=(float(p.width)+bias)/float(image.width),v1=(float(p.height)+bias)/float(image.height);
    const float u0=bias/float(image.width),v0=bias/float(image.height);
    const Vertex quad[4]={{left,top,0,u0,v0,255,255,255,255},{right,top,0,u1,v0,255,255,255,255},
                          {right,bottom,0,u1,v1,255,255,255,255},{left,bottom,0,u0,v1,255,255,255,255}};
    constexpr std::uint16_t first[6]={0,1,2,0,2,3};
    for(unsigned i=0;i<bank.meshes();++i){const auto m=bank.mesh(i);
        std::memcpy(const_cast<std::uint8_t*>(m.vertices),quad,sizeof(quad));
        auto* indices=const_cast<std::uint8_t*>(m.indices);
        std::memset(indices,0,m.index_bytes);
        for(unsigned n=0;n<6;++n){indices[n*2]=std::uint8_t(first[n]);indices[n*2+1]=std::uint8_t(first[n]>>8);}
    }
    return Error::none;
}
}
