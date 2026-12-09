// Private single-visit profiling. The render worker is drained before save().
#pragma once
#include "../../source/native_renderer/contracts.hpp"
#include <array>
#include <cinttypes>

namespace uploads {
using sm64ds::render::Error;
using sm64ds::render::Texture;
struct Sample {
    std::uint64_t begin, end, publish_ticks, generation;
    unsigned window, end_window, slot, sharp, has_shadow, bytes, calls, failed, error;
};
static std::array<Sample, 2048> samples;
static std::size_t used;
static bool overflow;
static thread_local Sample* current;

template<class Operation> Result publish(unsigned bytes, Operation operation) {
    if (!current) return operation();
    const auto begin = svcGetSystemTick();
    const auto result = operation();
    current->publish_ticks += svcGetSystemTick() - begin;
    ++current->calls;
    if (R_SUCCEEDED(result)) current->bytes += bytes;
    else ++current->failed;
    return result;
}

bool save() {
    auto* f = std::fopen(FT_OUTPUT "/uploads.csv", "wb");
    if (!f) return false;
    bool ok = std::fputs("window,end_window,begin_tick,end_tick,texture_slot,generation,sharp,has_shadow,"
                         "published_bytes,publish_calls,failed_calls,publish_ticks,error\n", f) >= 0;
    for (std::size_t i = 0; i < used && ok; ++i) {
        const auto& s = samples[i];
        ok = std::fprintf(f,"%u,%u,%" PRIu64 ",%" PRIu64 ",%u,%" PRIu64 ",%u,%u,%u,%u,%u,%" PRIu64 ",%u\n",
            s.window,s.end_window,s.begin,s.end,s.slot,s.generation,s.sharp,s.has_shadow,
            s.bytes,s.calls,s.failed,s.publish_ticks,s.error) >= 0;
    }
    return std::fclose(f) == 0 && ok && used && !overflow;
}

extern "C" Error original(void*, const std::uint32_t*, Texture&, bool, std::uint32_t*, bool*, std::uint32_t)
    asm("__real__ZN6sm64ds6render14Citro3DBackend18upload_frame_imageEPKmRNS0_6HandleINS0_10TextureTagEEEbPmPbm");
extern "C" Error timed(void*, const std::uint32_t*, Texture&, bool, std::uint32_t*, bool*, std::uint32_t)
    asm("__wrap__ZN6sm64ds6render14Citro3DBackend18upload_frame_imageEPKmRNS0_6HandleINS0_10TextureTagEEEbPmPbm");
extern "C" Error timed(void* self, const std::uint32_t* pixels, Texture& texture, bool sharp,
                       std::uint32_t* shadow, bool* changed, std::uint32_t candidates) {
    const auto window = active_window.load();
    if (!window || used == samples.size()) {
        if (window) overflow = true;
        return original(self,pixels,texture,sharp,shadow,changed,candidates);
    }
    auto& s = samples[used++];
    s.window = window;
    s.sharp = sharp;
    s.has_shadow = shadow != nullptr;
    current = &s;
    s.begin = svcGetSystemTick();
    const auto result = original(self,pixels,texture,sharp,shadow,changed,candidates);
    s.end = svcGetSystemTick();
    current = nullptr;
    s.end_window = active_window.load();
    s.generation = texture.generation;
    s.slot = texture.slot;
    s.error = unsigned(result);
    return result;
}
}

extern "C" Result __real_GSPGPU_FlushDataCache(const void*, u32);
extern "C" Result __wrap_GSPGPU_FlushDataCache(const void* data, u32 size) {
    return uploads::publish(size, [&]{ return __real_GSPGPU_FlushDataCache(data, size); });
}
extern "C" Result __real_svcStoreProcessDataCache(Handle, u32, u32);
extern "C" Result __wrap_svcStoreProcessDataCache(Handle process, u32 address, u32 size) {
    return uploads::publish(size, [&]{ return __real_svcStoreProcessDataCache(process, address, size); });
}
