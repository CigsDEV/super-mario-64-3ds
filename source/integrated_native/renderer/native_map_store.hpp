#pragma once
#include "affine_image.hpp"
#include "ntr/ppu.h"
#include <algorithm>
#include <array>

namespace sm64ds::render {
struct NativeMapStore {
    ntr::Framebuffer foreground{};
    ntr::Framebuffer* behind = nullptr;
    AffineImage image{};
    // BUILD164: this capture's sprite quads (image.objects points here).
    std::array<AffineObject,128> objects{};

    bool prepare(ntr::PpuGpuAffineLayer& layer) {
        // The PPU can touch the planes before refusing a publication.
        image.serial = 0;
        return ntr::ppu_prepare_native_affine(ntr::ENGINE_B, foreground, layer, behind);
    }

    void hold(const NativeMapStore& previous) {
        if (image.serial && image.serial == previous.image.serial) return;
        foreground = previous.foreground;
        image = previous.image;
        image.foreground = &foreground.px[0][0];
        if (image.object_count) {
            std::copy(previous.objects.begin(), previous.objects.begin() + image.object_count, objects.begin());
            image.objects = objects.data();
        }
        ntr::ppu_native_affine_clone(foreground, previous.foreground);
        if (image.layers) {
            *behind = *previous.behind;
            image.behind = &behind->px[0][0];
            ntr::ppu_native_affine_clone(*behind, *previous.behind);
        }
    }
};
}
