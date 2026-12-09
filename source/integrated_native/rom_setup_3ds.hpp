#pragma once
#include <cerrno>
#include <sys/stat.h>
// First-run installation precedes every game/audio/renderer allocation. The
// loading screen borrows gfx's existing framebuffers and owns no worker thread.
#include "rom_bootstrap.hpp"
#include "rom_discovery.hpp"
#include "dsp_bootstrap.hpp"
#include "rom_art.hpp"
#include "packed_assets_3ds.hpp"
#include "loading_screen_3ds.hpp"
#if SM64DS_TITLE_LOGO
#include "title_logo.hpp" // BUILD173: the 3DS logo on the boot loading screen
#endif
#include <3ds.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>

namespace rom_setup_3ds {
inline void log_memory(const char* phase) {
    const auto heap=mallinfo();
    const auto boot=boot_memory::statistics();
    std::printf("ROM-only memory phase=%s heapUsed=%d heapFree=%d linearFree=%lu bootLive=%lu bootBlocks=%lu bootPeak=%lu\n",
        phase,heap.uordblks,heap.fordblks,(unsigned long)linearSpaceFree(),
        (unsigned long)boot.live_bytes,(unsigned long)boot.live_blocks,(unsigned long)boot.peak_bytes);
}
struct Timing { uint64_t start=0,phase_start=0,last_log=0;const char* phase=nullptr; };
inline Timing timing;
inline bool progress(const rom_bootstrap::Progress& value,void* context) {
    const uint64_t now=svcGetSystemTick();
    if(!timing.start)timing.start=now;
    const bool changed=!timing.phase||std::strcmp(timing.phase,value.phase)!=0;
    if(changed){timing.phase=value.phase;timing.phase_start=now;}
    if(changed||now-timing.last_log>=uint64_t(SYSCLOCK_ARM11)*5||value.done==value.total){
        const double seconds=double(now-timing.phase_start)/SYSCLOCK_ARM11;
        std::printf("Setup I/O phase=%s elapsed=%.3f phase_seconds=%.3f bytes=%llu/%llu members=%u/%u phase_KiB_s=%.1f\n",
            value.phase,double(now-timing.start)/SYSCLOCK_ARM11,seconds,
            (unsigned long long)value.done,(unsigned long long)value.total,value.files_done,value.files_total,
            seconds>0?double(value.done)/1024/seconds:0);
        timing.last_log=now;
    }
    return static_cast<loading_screen::Session*>(context)->update(
        value.phase,value.done,value.total,value.files_done,value.files_total);
}
inline bool failure(loading_screen::Session& screen,loading_screen::Error kind,const char* detail) {
    // Keep the precise operation/path/result in the log; the on-screen title
    // and recovery hint come from the same system-language dictionary.
    std::fprintf(stderr,"FATAL: ROM-only setup error=%u: %s\n",unsigned(kind),detail);
    screen.error(kind);
    loading_screen::CtrBackend input;input.error_mode=true;
    for(;;) {
        if(!input.poll()||(hidKeysDown()&KEY_START))break;
        svcSleepThread(50000000);
    }
    screen.close();dsp_bootstrap::release_after_audio_shutdown();return false;
}
// A fresh SD card has no game folder. Create it so the ROM-missing screen
// points at a folder that exists; an existing folder is left untouched.
inline void ensure_game_directory(){
    for(const char* path:{"sdmc:/3ds","sdmc:/3ds/sm64ds","sdmc:/3ds/sm64ds/dumps"}){
        if(::mkdir(path,0777)==0)std::printf("ROM-only setup created %s\n",path);
        else if(errno!=EEXIST)std::printf("ROM-only setup cannot create %s errno=%d\n",path,errno);
    }
}
// Everything derived from the ROM comes from one file made on a computer by the
// SM64DS extractor: the companion data and the native renderer banks.
inline constexpr const char* data_path="sdmc:/3ds/sm64ds/data.sm64ds";
inline bool prepare() {
    timing={};
    ensure_game_directory();
    setup_power::Scope power;
    log_memory("before-art");
    const auto language=loading_screen::detect_language();
    rom_art::Resources artwork;
    const bool art_ready=artwork.load_embedded();
#if SM64DS_TITLE_LOGO
    loading_screen::Artwork views=artwork.views();
    if(art_ready)views.logo=loading_screen::Image{title_logo::loading_pixels(),title_logo::kWidth,title_logo::kHeight};
    loading_screen::Session screen(&views,language);
#else
    loading_screen::Session screen(&artwork.views(),language);
#endif
    std::printf("ROM-only artwork loaded=%u loading_language=%u\n",unsigned(art_ready),unsigned(language));
    log_memory("before-data");
    struct stat st{};
    if(::stat(data_path,&st)!=0||!S_ISREG(st.st_mode)){
        // Older setups left prepared.sm64ds/mario.sm64ds or a ROM here; neither is read any more.
        const auto older=packed_assets::next("sdmc:/3ds/sm64ds");
        std::printf("Packed setup: %s missing; other .sm64ds=%s\n",data_path,older.found?older.path.c_str():"none");
        return failure(screen,older.found?loading_screen::Error::DataOutdated:loading_screen::Error::DataMissing,
            "No data.sm64ds in sdmc:/3ds/sm64ds/. Make it from your ROM with the SM64DS extractor on a computer.");
    }
    std::printf("Packed setup started; package=%s schema=%s native_banks=%u bank_set=%s\n",data_path,
        rom_install_manifest::schema_id,unsigned(native_bank_set::count),native_bank_set::sha256_hex);
    const auto assets=packed_assets::verify(data_path,progress,&screen);
    if(!assets.ok){
        if(assets.error.compare(0,16,"Cancelled during")==0){
            std::puts("Packed setup cancelled; data.sm64ds retained");screen.close();return false;}
        auto kind=loading_screen::Error::DataOutdated;
        if(assets.error.find("Insufficient memory")==0)kind=loading_screen::Error::Memory;
        else if(assets.error.find("Cannot open")==0||assets.error.find("Cannot read")==0)kind=loading_screen::Error::Storage;
        std::printf("Packed setup rejected: %s: %s\n",data_path,assets.error.c_str());
        return failure(screen,kind,assets.error.c_str());
    }
    if(!packed_assets::mount(data_path))return failure(screen,loading_screen::Error::Storage,"Cannot mount verified data.sm64ds");
    log_memory("after-data");
    if(setenv("SM64DS_ASSET_ROOT",assets.root.c_str(),1)!=0)
        return failure(screen,loading_screen::Error::Memory,"Could not set the game asset directory");
    // The renderer banks are served from data.sm64ds. Only an explicit SD
    // folder (developer env.txt) overrides it; RomFS no longer carries banks.
    const char* banks=std::getenv("SM64DS_FRESH_NATIVE_ASSETS");
    if((!banks||std::strncmp(banks,"sdmc:",5))&&setenv("SM64DS_FRESH_NATIVE_ASSETS","s64:/native",1)!=0)
        return failure(screen,loading_screen::Error::Memory,"Could not set the native bank directory");
    std::printf("Native banks root=%s indexed=%u\n",std::getenv("SM64DS_FRESH_NATIVE_ASSETS"),unsigned(packed_native::index.count));
    // Firmware is read from this console's own system content when the usual
    // SD/launcher component is absent. No firmware is shipped or downloaded.
    screen.stage(loading_screen::Stage::Audio);
    const auto audio=dsp_bootstrap::ensure();
    std::printf("ROM-only DSP setup ok=%u prepared=%u source=%s result=%08lx\n",
        unsigned(audio.ok),unsigned(audio.prepared),audio.source?audio.source:"none",(unsigned long)audio.code);
    if(!audio.ok)return failure(screen,loading_screen::Error::Audio,audio.error);
    log_memory("after-DSP");
    std::printf("ROM-only setup complete; root=%s written=%u reused=%u files=%zu bytes=%llu\n",
        assets.root.c_str(),assets.written,assets.reused,rom_install_manifest::file_count,
        (unsigned long long)rom_install_manifest::total_bytes);
    screen.stage(loading_screen::Stage::Ready);
    if(!power.completed()){screen.close();return false;}
    screen.close();return true;
}
}
