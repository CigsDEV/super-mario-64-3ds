// Same retail menu ABI as port/tests/menu_save_transactions.cpp. Only the
// menu allocation, summary/UI and DS memory callbacks are fixture-owned.
#include "SaveData.h"
#include "port.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
struct alignas(4) Slot { unsigned char bytes[68]; };
Slot slots[3];
Slot* menu;
Slot expected(unsigned slot, bool latest = false) {
    Slot result{};
    std::memcpy(result.bytes, "8000", 4);
    result.bytes[4] = 1;  // in use
    result.bytes[8] = 8;
    result.bytes[20] = (latest ? 0x90 : 0x80) + slot;
    result.bytes[50] = (latest ? 60 : 30) + slot;
    result.bytes[65] = slot;
    return result;
}
}

extern "C" {
alignas(4) unsigned char data_0209caa0[0x400];
unsigned char data_0209cae4[740];
int func_0203da3c() { return 0; }
void func_0205a588(void* dst, unsigned value, unsigned size) { std::memset(dst,value,size); }
void CpuCopy8(const void* src, void* dst, unsigned size) { std::memcpy(dst,src,size); }
void* _ZN6Memory13operator_new2Ej(unsigned size) {
    if (menu || size != sizeof slots) std::abort();
    return slots;
}
void func_ov007_020cc0e4(void* p) { menu = static_cast<Slot*>(p); }
void* func_ov007_020cc0cc(int i) {
    if (!menu || i < 0 || i >= 3) std::abort();
    return &menu[i];
}
void func_ov007_020cc168(unsigned) {}  // summary redraw
void SetSoundMode(int) { std::abort(); }
void TurnBacklightOn() { std::abort(); }
void TurnBacklightOff() { std::abort(); }
int func_ov007_020cc118(int,unsigned) { std::abort(); }
int _ZN8SaveData16ReadMinigameDataEP16MinigameSaveData(void*) { std::abort(); }
void _ZN8SaveData13SaveMinigamesEP16MinigameSaveData(void*) { std::abort(); }
void _ZN5Sound22StopLoadedMusic_Layer1Ej(unsigned) { std::abort(); }
unsigned char func_ov007_020cc600(int);
}

#ifdef __3DS__
extern "C" void sm64ds_save_flush();
extern "C" int __real_sm64ds_save_write_behind(const char*,const void*,unsigned);
static unsigned queued;
static bool rejected;
extern "C" int __wrap_sm64ds_save_write_behind(const char* path,const void* data,unsigned size) {
    if (std::strcmp(path, FT_OUTPUT "/slots.bin") != 0) std::abort();
    int accepted = __real_sm64ds_save_write_behind(path,data,size);
    if (accepted) ++queued;
    else rejected = true;
    return accepted;
}
#endif

static bool matches(unsigned i, const Slot& want) {
    Slot read{};
    return SaveData::ReadFileData(i,reinterpret_cast<FileSaveData*>(&read)) == 1 &&
           std::memcmp(&want,&read,sizeof read) == 0 &&
           std::memcmp(&want,&menu[i],sizeof read) == 0;
}

static bool seed(unsigned i, bool latest = false) {
    menu[i] = expected(i,latest);
    menu[i].bytes[4] = 0;  // SaveFile must set the in-use bit.
    return SaveData::SaveFile(i,reinterpret_cast<FileSaveData*>(&menu[i])) == 1;
}

const char* exercise_slots(bool fresh_load) {
    std::memset(data_0209caa0+0x48,0xff,4);
    if (func_ov007_020cc600(20) || menu != slots) return "menu read";
    if (fresh_load) {
        for (unsigned i=0; i<3; ++i)
            if (!matches(i,expected(i,true))) return "fresh slot contents";
        return nullptr;
    }

    Slot blank{};
    std::memcpy(blank.bytes,"8000",4);
    blank.bytes[8] = 8;
    blank.bytes[65] = 3;
    for (unsigned i=0; i<3; ++i)
        if (!matches(i,blank)) return "initial slots";
    if (func_ov007_020cc600(22)) return "initialize unused slots";

    constexpr unsigned pairs[][2] = {{0,1},{0,2},{1,0},{1,2},{2,0},{2,1}};
    for (unsigned pair=0; pair<6; ++pair) {
        for (unsigned i=0; i<3; ++i)
            if (!seed(i)) return "seed slots";
        if (func_ov007_020cc600(11+pair)) return "copy command";
        for (unsigned i=0; i<3; ++i)
            if (!matches(i,expected(i==pairs[pair][1] ? pairs[pair][0] : i)))
                return "copy changed wrong slot";
    }
    for (unsigned i=0; i<3; ++i) {
        if (func_ov007_020cc600(8+i) || !matches(i,blank)) return "erase slot";
    }
    for (unsigned i=0; i<3; ++i)
        if (!seed(i,true)) return "final slot write";
#ifdef __3DS__
    if (rejected || queued != 3+6*(3+1)+3+3) return "write-behind enqueue count";
    sm64ds_save_flush();
#endif
    // Check immediately after flush, before exit handlers or the fresh load
    // can hide a stale image. Verify the newest payload in BOTH cart halves.
    static unsigned char image[8192];
    FILE* f = std::fopen(FT_OUTPUT "/slots.bin","rb");
    if (!f) return "flushed cart missing";
    bool ok = std::fread(image,1,sizeof image,f)==sizeof image &&
              std::fgetc(f)==EOF && !std::ferror(f);
    if (std::fclose(f) || !ok) return "flushed cart size";
    for (unsigned i=0; i<3; ++i) {
        Slot want=expected(i,true);
        const unsigned char* primary=image+128*i;
        if (std::memcmp(primary+2,"ds mario",8) ||
            std::memcmp(primary+10,&want,sizeof want) ||
            std::memcmp(primary,primary+4096,10+sizeof want))
            return "flushed primary/mirror mismatch";
    }
    return nullptr;
}
