// Private entry overlay for the sealed Forge Tour. All payload I/O finishes before smoke_main.
#pragma once
#include "port.h"
#include "rom_setup_3ds.hpp"

namespace forge_sd {
constexpr char directory[] = FT_ROOT "/sd-journey";
constexpr char pack[] = FT_ROOT "/sd-journey/owner.sm64ds";
constexpr char partial[] = FT_ROOT "/sd-journey/owner.part";

// Sealed objects also use absolute SD paths for options, logo and learned file lists.
// Route the SD driver's path operations only. Reads on the s64: device and the
// shared FSFILE_Read handle retain their original code throughout the benchmark.
inline const devoptab_t* original;
inline devoptab_t isolated;
struct Path {
    char storage[256];
    const char* get(_reent* r, const char* input) {
        const char* p = std::strncmp(input, "sdmc:", 5) == 0 ? input + 5 : input;
        constexpr char retail[] = "/3ds/sm64ds";
        constexpr size_t n = sizeof retail - 1;
        if (std::strncmp(p, retail, n) || (p[n] && p[n] != '/')) return input;
        const int len = std::snprintf(storage, sizeof storage, "%s%s", directory, p + n);
        if (len >= 0 && size_t(len) < sizeof storage) return storage;
        r->_errno = ENAMETOOLONG;
        return nullptr;
    }
};

template<auto operation>
int one_path(_reent* r, const char* path) {
    Path mapped;
    const char* p = mapped.get(r, path);
    return p ? (original->*operation)(r, p) : -1;
}

inline bool isolate_sd() {
    const int device = FindDevice("sdmc:");
    if (device < 0) return false;
    original = devoptab_list[device];
    if (std::strcmp(original->name, "sdmc")) return false;
    isolated = *original;
    isolated.open_r = [](_reent* r, void* fd, const char* path, int flags, int mode) {
        Path mapped;
        const char* p = mapped.get(r, path);
        return p ? original->open_r(r, fd, p, flags, mode) : -1;
    };
    isolated.stat_r = isolated.lstat_r = [](_reent* r, const char* path, struct stat* st) {
        Path mapped;
        const char* p = mapped.get(r, path);
        return p ? original->stat_r(r, p, st) : -1;
    };
    isolated.diropen_r = [](_reent* r, DIR_ITER* dir, const char* path) {
        Path mapped;
        const char* p = mapped.get(r, path);
        return p ? original->diropen_r(r, dir, p) : nullptr;
    };
    isolated.mkdir_r = [](_reent* r, const char* path, int mode) {
        Path mapped;
        const char* p = mapped.get(r, path);
        return p ? original->mkdir_r(r, p, mode) : -1;
    };
    isolated.rename_r = [](_reent* r, const char* old_path, const char* new_path) {
        Path from, to;
        const char* a = from.get(r, old_path);
        const char* b = to.get(r, new_path);
        return a && b ? original->rename_r(r, a, b) : -1;
    };
    isolated.chdir_r = one_path<&devoptab_t::chdir_r>;
    isolated.unlink_r = one_path<&devoptab_t::unlink_r>;
    isolated.rmdir_r = one_path<&devoptab_t::rmdir_r>;
    devoptab_list[device] = &isolated;
    return true;
}

inline bool remove_owned(const char* path) {
    if (!std::remove(path) || errno == ENOENT) return true;
    std::fprintf(stderr, "Forge SD cleanup failed path=%s errno=%d\n", path, errno);
    return false;
}
inline bool cleanup() {
    const bool a = remove_owned(partial);
    const bool b = remove_owned(pack);
    return a && b;
}

inline bool copy_pack() {
    // Recover only these fixture-owned files if power or the receiver timer interrupted a run.
    if (!cleanup() || !remove_owned(FT_ROOT "/sd-journey/level-files.bin") ||
        !remove_owned(FT_ROOT "/sd-journey/level-files.tmp")) return false;
    FILE* src = std::fopen("romfs:/mario.sm64ds", "rb");
    if (!src) return false;
    FILE* dst = std::fopen(partial, "wb");
    bool ok = dst != nullptr;
    unsigned char data[32768];
    uint64_t total = 0;
    while (ok) {
        const size_t n = std::fread(data, 1, sizeof data, src);
        if (!n) { ok = std::feof(src) && !std::ferror(src); break; }
        size_t at = 0;
        while (at < n) {
            const size_t written = std::fwrite(data + at, 1, n - at, dst);
            if (!written || std::ferror(dst)) { ok = false; break; }
            at += written;
        }
        total += at;
    }
    if (std::fclose(src)) ok = false;
    if (dst && ok && (std::fflush(dst) || ::fsync(::fileno(dst)))) ok = false;
    if (dst && std::fclose(dst)) ok = false;
    return ok && total == packed_assets::header_bytes + rom_install_manifest::total_bytes &&
        std::rename(partial, pack) == 0;
}
inline bool prepare() {
    using namespace rom_setup_3ds;
    if (!copy_pack()) {
        std::fprintf(stderr, "Forge SD pack copy failed path=%s errno=%d\n", pack, errno);
        return false;
    }
    timing = {};
    setup_power::Scope power;
    rom_art::Resources art;
    art.load_embedded();
    loading_screen::Session screen(&art.views(), loading_screen::detect_language());
    auto assets = packed_assets::verify(pack, progress, &screen);
    if (!assets.ok) {
        std::fprintf(stderr, "Forge SD verify failed: %s\n", assets.error.c_str());
        screen.close();
        return false;
    }
    // Verify the same SD handle that future uncached member reads will use.
    unsigned char header[8];
    const bool active = packed_assets::mount(pack) && packed_assets::shared_handle &&
        packed_assets::shared_read == packed_assets::read_shared &&
        packed_assets::shared_read(0, header, sizeof header) == sizeof header &&
        !std::memcmp(header, "SM64DSP1", sizeof header);
    if (!active || !packed_assets::small_ready || std::strcmp(packed_assets::small_path, pack)) {
        std::fprintf(stderr, "Forge SD shared handle or verified cache unavailable: %s\n", pack);
        screen.close();
        return false;
    }
    unsigned cached = 0;
    for (auto offset : packed_assets::small_offsets) cached += offset != 0;
    if (std::printf("Forge JOURNEY source=%s shared_handle=active cached_members=%u\n",
                    packed_assets::mounted_path, cached) < 0 || std::fflush(stdout) ||
        setenv("SM64DS_ASSET_ROOT", assets.root.c_str(), 1)) {
        screen.close();
        return false;
    }
    screen.stage(loading_screen::Stage::Audio);
    const auto dsp = dsp_bootstrap::ensure();
    if (!dsp.ok) std::fprintf(stderr, "Forge SD DSP setup failed: %s\n", dsp.error);
    screen.stage(loading_screen::Stage::Ready);
    const bool ready = dsp.ok && power.completed();
    screen.close();
    return ready;
}
} // namespace forge_sd
