#pragma once
#include <cstdint>

// BUILD164: what the PPU's native map publication (native_map_objects_patch,
// tools/prepare_integrated_native_renderer.py) hands to its OBJ consumer, so
// the bottom screen's sprites (minimap icons, arrow, stars) become GPU quads
// sampled from an atlas instead of pixels the CPU writes into the map's
// planes. Plain types only: ppu.cpp includes this header.
namespace sm64ds::render::ds2d {

struct ObjFrame {
    const std::uint8_t* oam=nullptr;          // engine B OAM, 1 KiB
    std::uint32_t dispcnt=0;
    const std::uint8_t* drawn=nullptr;        // OAM entries with an on-screen box, ascending
    unsigned count=0;
    const std::uint8_t* vram=nullptr;         // engine B OBJ VRAM, addressed modulo vram_mask+1
    std::uint32_t vram_mask=0x1ffffu;
    const std::uint16_t* palette=nullptr;     // 256 OBJ colours (BGR555)
    // GPU text layers: OBJ of priority > split lie between the map and the
    // layers (0xff: no layers).
    unsigned split=0xffu;
    // BGs the PPU merged into the CPU overlay (the foreground plane's base):
    // their priority range, and whether some of its pixels blend on the GPU.
    bool overlay=false,overlay_blended=false;
    unsigned overlay_min=4u,overlay_max=0u;
    // Alpha of a semi-transparent OBJ the GPU blends over the map (BUILD140);
    // 0: the CPU samples the map for it, so it stays in the planes.
    unsigned obj_alpha=0;
    // The PPU's serial of every OBJ input (OAM, palette, tile bytes,
    // DISPCNT, BLDCNT, BLDALPHA); 0 when it does not key them.
    std::uint64_t serial=0;
};

// Why the sprites of an admitted map stayed in the CPU planes (receipt
// column fallback_2d, above ds2d::MapRefusal's bits).
enum ObjRefusal : std::uint32_t {
    obj_unsupported=1u<<9,  // window/bitmap OBJ, 256-colour OBJ with extended palettes
    obj_priority=1u<<10,    // sprites interleave with the CPU overlay's priorities
    obj_semi=1u<<11,        // semi-transparent OBJ the GPU cannot blend alone
    obj_atlas=1u<<12,       // the cells do not fit the atlas this update
    obj_range=1u<<13,       // a rotated OBJ samples beyond its cell's margin
};
}
