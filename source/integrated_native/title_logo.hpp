#pragma once
// BUILD174: the owner's "Super Mario 64 3DS" logo replaces the title logo on the
// title/main menu top screen and on the boot loading screen.
//
// The menu's top screen is drawn from prepared canvases (data.sm64ds), not from
// the overlay's tiles: canvas 5206 is the logo layer (overlay 7 NCCG 0 through
// BG map 2, sheet pixel (x,y) at canvas (x+8,y+16)) above the sky canvas 5207.
// The overlay itself stays original: its CRCs gate that native route
// (menu_backgrounds.cpp), and BUILD173 patching its tiles blanked the screen.
#include <cstddef>
#include <cstdint>

namespace title_logo {
inline constexpr unsigned kWidth=240,kHeight=128;
// Prepared canvas of the title's top-screen logo layer and where the sheet lies on it.
inline constexpr std::uint32_t kCanvasBank=5206;
inline constexpr unsigned kCanvasX=8,kCanvasY=16,kCanvasSize=256;

// The logo as A1R5G5B5 (bit 15 = opaque: alpha >= 128), kWidth x kHeight, in
// the framing of the original sheet, for loading_screen::Artwork::logo.
const std::uint16_t* loading_pixels() noexcept;
}

// For the native renderer (scene_renderer.cpp, canvas_picture.hpp): the RGBA
// picture for canvas `bank`, or null. geometry receives width, height, x, y,
// canvas width and canvas height.
extern "C" const std::uint32_t* sm64ds_canvas_picture(std::uint32_t bank,unsigned geometry[6]);
