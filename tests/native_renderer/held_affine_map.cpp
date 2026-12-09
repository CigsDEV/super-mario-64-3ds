#include "native_map_store.hpp"
#include <cassert>
#include <cstring>

namespace ntr {
static unsigned clones;
void ppu_native_affine_clone(const Framebuffer&, const Framebuffer&) { ++clones; }
bool ppu_prepare_native_affine(Engine, Framebuffer& foreground, PpuGpuAffineLayer&, Framebuffer* behind) {
    foreground.px[0][0] = 99;
    if (behind) behind->px[0][0] = 98;
    return false;
}
}

int main() {
    using sm64ds::render::NativeMapStore;
    static NativeMapStore a, b;
    static ntr::Framebuffer back_a, back_b;
    a.behind = &back_a;
    b.behind = &back_b;
    a.image.foreground = &a.foreground.px[0][0];
    a.foreground.px[0][0] = 41;
    a.image.serial = 1;
    b.hold(a);
    assert(b.image.serial == 1 && b.image.foreground == &b.foreground.px[0][0]);
    assert(b.foreground.px[0][0] == 41 && ntr::clones == 1);
    a.hold(b);
    assert(ntr::clones == 1);

    a.image.layers = 1;
    a.image.serial = 2;
    a.image.behind = &back_a.px[0][0];
    back_a.px[0][0] = 17;
    b.hold(a);
    assert(b.image.behind == &back_b.px[0][0] && back_b.px[0][0] == 17 && ntr::clones == 3);
    a.hold(b);
    assert(ntr::clones == 3);

    ntr::PpuGpuAffineLayer layer{};
    assert(!b.prepare(layer) && !b.image.serial);
    assert(b.foreground.px[0][0] == 99 && back_b.px[0][0] == 98);
    b.hold(a);
    assert(!std::memcmp(&b.foreground, &a.foreground, sizeof(b.foreground)));
    assert(!std::memcmp(&back_b, &back_a, sizeof(back_a)) && ntr::clones == 5);
    a.image.serial = b.image.serial = 0;
    b.hold(a);
    assert(ntr::clones == 7);
}
