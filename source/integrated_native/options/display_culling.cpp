#include "display_culling.hpp"
#include "enhance_settings.h"
#include <cstring>
#include <cstdio>
extern "C" void __real__ZN7Clipper13Func_0201559CEv(void*);
// BUILD159: the native renderer draws the top-screen scene 1.25x wider in every
// SCREEN mode (sm64ds_fresh_native_projection). The game's actor frustum has to
// follow the picture, not the option: with Stretch or Original it stayed 4:3
// and doors or trees vanished in the outer 40 pixels (GitHub issue 4).
extern "C" int sm64ds_fresh_native_wide_scene(void) __attribute__((weak));
// BUILD168: in 3D each eye's picture moves up to 6 pixels sideways; a 4%
// wider frustum keeps edge actors in both eyes.
extern "C" int sm64ds_fresh_native_stereo_active(void) __attribute__((weak));
extern "C" void __wrap__ZN7Clipper13Func_0201559CEv(void* self){
 // Verified Clipper layout: signed32aspect at0x4c. The original rebuild owns
 // all four plane calculations and normalization. Temporarily widen its input,
 // then restore the canonical aspect so repeated calls never compound it.
 if(!self)return;
 auto* field=static_cast<unsigned char*>(self)+0x4c;
 int32_t original;std::memcpy(&original,field,sizeof original);
 const auto mode=enhance::live().screen_mode.load(std::memory_order_relaxed);
 const bool native_wide=sm64ds_fresh_native_wide_scene&&sm64ds_fresh_native_wide_scene();
 int32_t adjusted=display_culling::aspect(original,native_wide?1:mode);
 if(native_wide&&sm64ds_fresh_native_stereo_active&&sm64ds_fresh_native_stereo_active())adjusted=int32_t(int64_t(adjusted)*26/25);
 std::memcpy(field,&adjusted,sizeof adjusted);
 __real__ZN7Clipper13Func_0201559CEv(self);
 std::memcpy(field,&original,sizeof original);
 static int last=-1;
 if(last!=mode){last=mode;std::printf("Display culling mode=%u native=%u aspect=%ld planeAspect=%ld horizontalScale=%s nearFar=original verticalFov=original\n",unsigned(mode),unsigned(native_wide),long(original),long(adjusted),adjusted!=original?"1.25":"1.0");}
}
