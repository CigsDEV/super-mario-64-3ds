#pragma once
#include <algorithm>
#include <cstdint>

namespace sm64ds::render::bridge_policy {
// Temporary PPU bridge policy, independent of the PPU storage/cache. The
// native geometry stays on the GPU. Only its window/effect overlay is built
// here; master brightness belongs to the final LCD, not this layer.
struct Pixel {
    std::uint32_t front=0, resolved=0;
    unsigned front_layer=5,front_priority=4,back_layer=5,back_priority=4;
    unsigned geometry_priority=0,window=63,obj_alpha=0;
    unsigned blend=0,alpha=0,brightness=0;
};
inline bool geometry_before(unsigned gp,unsigned layer,unsigned priority) noexcept {
    return gp<priority||(gp==priority&&(layer&127)!=4);
}
inline std::uint32_t foreground(const Pixel& p) noexcept {
    const auto layer=p.front_layer&127u;
    // Windows which hide BG0 must cover the geometry with the actual 2D
    // composite, even when that candidate normally lies behind BG0.
    if(!(p.window&1))return p.resolved|0xff000000u;
    const bool gx_front=geometry_before(p.geometry_priority,layer,p.front_priority);
    const unsigned mode=(p.blend>>6)&3;
    if(gx_front){
        // BLDCNT effects apply to BG0 only inside enabled effect windows.
        if((p.window&32)&&(p.blend&1)&&(mode==2||mode==3)){
            const auto strength=std::min(p.brightness,16u);
            return ((strength*255+8)/16<<24)|(mode==2?0x00ffffffu:0u);
        }
        return 0;
    }
    const bool semi=(p.front_layer&128)!=0;
    const bool gx_back=geometry_before(p.geometry_priority,p.back_layer,p.back_priority);
    const bool blend_first=semi||((p.window&32)&&mode==1&&layer<32&&(p.blend&(1u<<layer)));
    if(gx_back&&blend_first&&(p.blend&0x100)){
        const auto a=semi&&p.obj_alpha<=16?p.obj_alpha:std::min(p.alpha&31u,16u);
        const auto b=semi&&p.obj_alpha<=16?16-a:std::min((p.alpha>>8)&31u,16u);
        // Source-over exactly represents complementary alpha coefficients.
        // Other pairs still require the native two-source blend pass.
        if(a+b==16)return (p.front&0xffffffu)|(((a*255+8)/16)<<24);
    }
    return p.resolved|0xff000000u;
}
struct ForegroundPlanes {
    const std::uint32_t *front,*resolved;
    const std::uint8_t *front_layer,*front_priority,*back_layer,*back_priority;
    const std::uint8_t *window,*obj_alpha; // Absent planes mean window 63 and OBJ alpha 0.
};

namespace detail {
constexpr unsigned no_alpha=17;

inline std::uint32_t alpha_bits(unsigned coefficient) noexcept {
    return ((coefficient*255u+8u)/16u)<<24;
}

template<bool windows,bool blend_geometry,bool own_alpha>
inline bool compose_pixels(const ForegroundPlanes& p,std::uint32_t* out,unsigned count,
                           unsigned gp,std::uint32_t tone,unsigned first_targets,
                           unsigned register_alpha) noexcept {
    std::uint32_t any=0;
    for(unsigned i=0;i<count;++i){
        const unsigned window=windows?p.window[i]:63;
        std::uint32_t value;
        if(!(window&1)){
            value=p.resolved[i]|0xff000000u;
        }else{
            const unsigned front_layer=p.front_layer[i];
            if(geometry_before(gp,front_layer,p.front_priority[i])){
                value=(window&32)?tone:0;
            }else{
                unsigned coefficient=no_alpha;
                if constexpr(blend_geometry){
                    const unsigned layer=front_layer&127u;
                    if(front_layer&128){
                        coefficient=own_alpha?p.obj_alpha[i]:0;
                        if(coefficient>16)coefficient=register_alpha;
                    }else if((window&32)&&layer<32&&(first_targets&(1u<<layer))){
                        coefficient=register_alpha;
                    }
                }
                if(blend_geometry&&coefficient<=16&&geometry_before(gp,p.back_layer[i],p.back_priority[i]))
                    value=(p.front[i]&0xffffffu)|alpha_bits(coefficient);
                else value=p.resolved[i]|0xff000000u;
            }
        }
        out[i]=value;
        any|=value;
    }
    return any!=0;
}
} // namespace detail

// Resolve register effects once per plane. Priority and brightness need only
// the front metadata, and alpha reads the back planes only for blend candidates.
inline bool compose_foreground(const ForegroundPlanes& p,std::uint32_t* out,unsigned count,
                               unsigned gp,unsigned blend,unsigned alpha,unsigned brightness) noexcept {
    const unsigned mode=(blend>>6)&3;
    std::uint32_t tone=0;
    if((blend&1)&&(mode==2||mode==3))
        tone=detail::alpha_bits(std::min(brightness,16u))|(mode==2?0xffffffu:0u);
    if(!(blend&0x100)){
        if(p.window)return detail::compose_pixels<true,false,false>(p,out,count,gp,tone,0,0);
        return detail::compose_pixels<false,false,false>(p,out,count,gp,tone,0,0);
    }
    const auto a=std::min(alpha&31u,16u),b=std::min((alpha>>8)&31u,16u);
    const auto register_alpha=a+b==16?a:detail::no_alpha;
    const auto first_targets=mode==1?blend:0;
    if(p.window){
        if(p.obj_alpha)return detail::compose_pixels<true,true,true>(p,out,count,gp,tone,first_targets,register_alpha);
        return detail::compose_pixels<true,true,false>(p,out,count,gp,tone,first_targets,register_alpha);
    }
    if(p.obj_alpha)return detail::compose_pixels<false,true,true>(p,out,count,gp,tone,first_targets,register_alpha);
    return detail::compose_pixels<false,true,false>(p,out,count,gp,tone,first_targets,register_alpha);
}

inline bool geometry_effect_edge(std::uint32_t pixel,unsigned window,unsigned blend,unsigned brightness) noexcept {
    if(!(window&1))return false;
    Pixel p;p.window=window;p.blend=blend;p.brightness=brightness;
    return pixel==foreground(p);
}
// Extend only one proven background layer. Sampling the flattened image
// repeats logos/arrows and stretches foreground objects into the side bars.
// Columns 0..31 and 32..63 hold the left/right strips; unused columns stay 0.
inline bool sky_strips(const std::uint32_t* front,const std::uint32_t* back,
                       const std::uint8_t* fl,const std::uint8_t* bl,
                       std::uint32_t* out,unsigned blend,unsigned brightness,
                       bool reflected) noexcept {
    const unsigned mode=(blend>>6)&3;
    if(mode==1&&(blend&63)&&(blend&0x3f00))return false;
    auto source=[&](unsigned x){return reflected?(x<32?31-x:287-x):(x<32?224+x:x-32);};
    unsigned common=0x2f; // BG0..3 or backdrop, never OBJ
    for(unsigned y=0;y<192&&common;++y)for(unsigned x=0;x<64;++x){
        const auto i=y*256+source(x);common&=(1u<<(fl[i]&7))|(1u<<(bl[i]&7));
    }
    if(!common)return false;
    unsigned layer=0;while(!(common&(1u<<layer)))++layer;
    for(unsigned y=0;y<192;++y)for(unsigned x=0;x<64;++x){
        const auto i=y*256+source(x);auto color=(fl[i]&7)==layer?front[i]:back[i];
        if((mode==2||mode==3)&&(blend&(1u<<layer))){
            std::uint32_t rgb=0;const auto factor=std::min(brightness,16u);
            for(unsigned shift=0;shift<24;shift+=8){
                unsigned q=(color>>(shift+2))&63;
                q=mode==2?q+((63-q)*factor+8)/16:q-(q*factor+7)/16;
                rgb|=((q<<2)|(q>>4))<<shift;
            }
            color=rgb;
        }
        out[y*256+x]=color|0xff000000u;
    }
    return true;
}
}
