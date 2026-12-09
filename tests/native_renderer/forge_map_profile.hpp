// Private Forge capture on the game thread. The runtime associates a completed
// map preparation with its own frame before giving that frame to the worker.
#pragma once
#include <cstdint>

namespace forge_map {
struct Snapshot {
    std::uint64_t start, synced, admitted, background, finished;
    std::uint64_t raster, overlay;
    std::uint32_t miss, sprites, layers, redrawn, full;
};
extern Snapshot latest;
}
