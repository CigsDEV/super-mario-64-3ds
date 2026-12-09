#pragma once
// BUILD164: what the render worker still checks in a frame the game thread
// captured (SceneFrame, sealed and leased; the worker only reads it).
//
// The capture already refused, on the game thread and before publication:
//  - every lighting state whose LightingInput fails validate_lighting
//    (LightingPalette::intern), so resolve_lighting over a captured palette
//    can only refuse an index;
//  - every part whose material fails valid() or whose pose is not finite
//    (model_instance.cpp parameters(); later parts of the same binding copy
//    the material that passed), and every part with an owned texture.
// The worker keeps the cheap index, finite-matrix and resource checks, and
// LightingCache::prepare still runs validate_lighting on every new lighting
// source before a uniform is written. What it no longer repeats is the
// per-state light/colour range walk and the per-part material walk.
//
// validate_parts() is NativeModel::validate_prepared's body, kept here so the
// host can compare the three modes; R is the model's view of its resources:
//   bool empty(unsigned part)            part has no distinct triangle
//   unsigned mesh(unsigned part)         its mesh index
//   bool lit_mesh(unsigned mesh)         backend lighting_compatible
//   Texture image(unsigned index)        the model's texture handle (index < images)
//   bool alive(Texture)                  backend texture_alive
//   bool fixed_uv(unsigned mesh,const FixedUv&), normal_uv(unsigned mesh,const NormalUv&)
#include "lighting_palette.hpp"
#include "model_instance.hpp"
#include <cstddef>

namespace sm64ds::render {
// resolve_lighting(view,i) for every i < state_count, minus validate_lighting.
inline Error captured_lighting_bounds(const LightingPaletteView& view) noexcept {
    if(!view.state_count)return Error::none;
    if(!view.state||view.state_count>LightingPalette::max_states||view.light_count>LightingPalette::max_lights)
        return Error::invalid_data;
    for(std::size_t i=0;i<view.state_count;++i){const auto& s=view.state[i];
        if(s.material.mask){if(!view.lights||s.lights>=view.light_count)return Error::invalid_data;}
        else if(s.lights!=no_lighting)return Error::invalid_data;
    }
    return Error::none;
}
enum class PartCheck : std::uint8_t {
    full,      // resolve_lighting per lit part, valid(material) per part (BUILD 133)
    resolved,  // BUILD134: the caller resolved every palette state first
    captured,  // BUILD164: a captured frame whose palette passed captured_lighting_bounds
};
template<class R>
Error validate_parts(const PreparedPart* instance,std::size_t count,std::size_t parts,std::size_t images,
                     const LightingPaletteView& lighting,PartCheck mode,R& r) noexcept {
    if(!instance||count!=parts)return Error::invalid_data;
    const bool captured=mode==PartCheck::captured;
    // One-entry memos (captured only): neighbouring parts share their mesh
    // and texture, and neither answer changes while the model is validated.
    unsigned last_mesh=~0u;bool last_lit=false;
    Texture last_texture{};bool last_alive=false,have_texture=false;
    for(std::size_t i=0;i<parts;++i){
        if(r.empty(unsigned(i)))continue;
        const auto& p=instance[i];
        if(!p.visible)continue;
        const unsigned mesh=r.mesh(unsigned(i));
        if(p.lighting!=no_lighting){
            if(mode!=PartCheck::full){if(p.lighting>=lighting.state_count)return Error::invalid_data;}
            else{LightingInput input;
                const auto error=resolve_lighting(lighting,p.lighting,input);if(error!=Error::none)return error;}
            bool lit;
            if(captured&&mesh==last_mesh)lit=last_lit;
            else{lit=r.lit_mesh(mesh);last_mesh=mesh;last_lit=lit;}
            if(!lit)return Error::invalid_data;
        }
        if(p.material.texture||!finite(p.object_to_clip)||(!captured&&!valid(p.material)))return Error::invalid_data;
        if(p.image!=ModelBank::no_texture&&p.image>=images)return Error::invalid_data;
        const auto texture=p.image==ModelBank::no_texture?Texture{}:r.image(p.image);
        bool alive;
        if(captured&&have_texture&&texture==last_texture)alive=last_alive;
        else{alive=r.alive(texture);last_texture=texture;last_alive=alive;have_texture=true;}
        if((p.image!=ModelBank::no_texture&&!texture)||!alive)return Error::stale_handle;
        if(p.material.uv_mode==UvMode::fixed&&(!texture||!r.fixed_uv(mesh,p.material.fixed_uv)))
            return Error::invalid_data;
        if(p.material.uv_mode==UvMode::normal&&(!texture||!r.normal_uv(mesh,p.material.normal_uv())))
            return Error::invalid_data;
    }
    return Error::none;
}
}
