#pragma once
#include "packed_assets.hpp"
#include <sys/iosupport.h>
#include <3ds.h>
#include <atomic>
#include <malloc.h>
#include <unistd.h>
extern "C" char* fake_heap_end; // libctru heap end (sbrk limit)
namespace packed_assets {
inline char mounted_path[1024]{};
inline bool mounted=false;
inline std::atomic<unsigned> live_streams{0};
inline int error(struct _reent* r,int code){r->_errno=code;return -1;}
inline const char* relative(const char* p){
    if(!p||std::strncmp(p,"s64:",4))return nullptr;
    p+=4;if(*p=='/')++p;return p;
}
inline int open_r(struct _reent* r,void* data,const char* path,int flags,int){
    if((flags&O_ACCMODE)!=O_RDONLY||(flags&(O_CREAT|O_TRUNC|O_APPEND|O_EXCL)))return error(r,EROFS);
    const char* name=relative(path);const int index=lookup(name);
    // Native renderer banks (s64:/native/NNNNN.nmd|nim) resolve through the package's own index.
    const int bank=index<0?packed_native::lookup(name):-1;
    if(index<0&&bank<0)return error(r,ENOENT);
    auto* stream=new(data) Stream{};errno=0;
    if(!(index>=0?stream->open(mounted_path,unsigned(index)):stream->open_native(mounted_path,unsigned(bank))))
        return error(r,errno?errno:EIO);
    ++live_streams;return 0;
}
inline int close_r(struct _reent* r,void* data){auto* stream=static_cast<Stream*>(data);const int result=stream->close();--live_streams;return result?error(r,EIO):0;}
inline ssize_t read_r(struct _reent* r,void* data,char* output,std::size_t size){
    auto* stream=static_cast<Stream*>(data);const auto result=stream->read(output,size);
    if(!result&&size&&stream->position<stream->size)return error(r,EIO);
    return ssize_t(result);
}
inline off_t seek_r(struct _reent* r,void* data,off_t offset,int whence){
    const auto result=static_cast<Stream*>(data)->seek(offset,whence);if(result<0)return error(r,EINVAL);return off_t(result);
}
inline void describe(struct stat* st,uint32_t size,bool directory=false){std::memset(st,0,sizeof(*st));st->st_mode=(directory?S_IFDIR:S_IFREG)|0444;st->st_nlink=1;st->st_size=size;}
inline int fstat_r(struct _reent*,void* data,struct stat* st){describe(st,static_cast<Stream*>(data)->size);return 0;}
inline int stat_r(struct _reent* r,const char* path,struct stat* st){
    const auto* name=relative(path);if(!name)return error(r,ENOENT);const int index=lookup(name);
    if(index>=0){describe(st,rom_install_manifest::files[index].size);return 0;}
    const int bank=packed_native::lookup(name);
    if(bank>=0){describe(st,packed_native::size(unsigned(bank)));return 0;}
    if(packed_native::directory(name)){describe(st,0,true);return 0;}
    const auto length=std::strlen(name);
    if(!length){describe(st,0,true);return 0;}
    if(!rom_bootstrap::detail::safe_relative(name))return error(r,ENOENT);
    for(const auto& entry:rom_install_manifest::files)if(!std::strncmp(name,entry.path,length)&&entry.path[length]=='/'){
        describe(st,0,true);return 0;}
    return error(r,ENOENT);
}
inline const devoptab_t device=[](){devoptab_t d{};d.name="s64";d.structSize=sizeof(Stream);
    d.open_r=open_r;d.close_r=close_r;d.read_r=read_r;d.seek_r=seek_r;d.fstat_r=fstat_r;d.stat_r=stat_r;d.lstat_r=stat_r;return d;}();
// One SD handle for the whole package: a member open is no SD open (each
// one cost ~25 ms in Azahar and several on hardware; a level load opens ~75).
// FSFILE_Read takes the offset, so the game and prefetch threads share it.
inline Handle shared_handle=0;
inline std::size_t read_shared(uint64_t offset,void* output,std::size_t amount){
    uint32_t got=0;
    if(R_FAILED(FSFILE_Read(shared_handle,&got,offset,output,uint32_t(amount)))){errno=EIO;return 0;}
    return got;
}
// ---- level preload: memory budget, clock, learned store ----------------------
// RAM residency budget. Old 3DS (80 MB mode): at most 10 MiB, and never below
// 4 MiB of free libc heap after an allocation (bank uploads, PPU cache ways and
// the DS game keep working). BUILD 163 on the Old 3DS CIA measured 13.3-14.0
// MiB of free heap in levels 15 and 18 with 1.4 MiB preloaded (about 14.7 MiB
// before it); the largest static level set (level 12: common 6.4 MiB +
// level 3.2 MiB) is 9.7 MiB, which leaves about 5 MiB free. Units over the
// budget stay on the SD (logged as skipped, then preload_miss in play).
// New 3DS 124 MB mode: 24 MiB, 8 MiB kept free.
namespace preload_3ds {
inline std::size_t cap=10u<<20,reserve=4u<<20,warm_cap=6u<<20;
inline std::size_t heap_free(){
    const struct mallinfo m=mallinfo();char* brk=static_cast<char*>(sbrk(0));
    const std::size_t unclaimed=(fake_heap_end&&brk!=reinterpret_cast<char*>(-1)&&fake_heap_end>brk)?std::size_t(fake_heap_end-brk):0;
    return std::size_t(m.fordblks)+unclaimed;
}
inline void* allocate(std::size_t n){
    using packed_preload::resident_bytes;
    if(resident_bytes[packed_preload::group_common]+resident_bytes[packed_preload::group_level]+n>cap)return nullptr;
    if(heap_free()<n+reserve)return nullptr;
    return std::malloc(n);
}
inline constexpr const char* store_path="sdmc:/3ds/sm64ds/preload-learned.bin";
inline bool store_read(void* out,std::size_t n){
    std::FILE* f=std::fopen(store_path,"rb");if(!f)return false;
    const bool ok=std::fread(out,1,n,f)==n;std::fclose(f);return ok;
}
inline bool store_write(const void* data,std::size_t n){
    static constexpr const char* temporary="sdmc:/3ds/sm64ds/preload-learned.tmp";
    std::FILE* f=std::fopen(temporary,"wb");if(!f)return false;
    const bool written=std::fwrite(data,1,n,f)==n;
    if(std::fclose(f)!=0||!written){std::remove(temporary);return false;}
    std::remove(store_path);return std::rename(temporary,store_path)==0;
}
inline void configure(){
    auto& host=packed_preload::host;
    if(osGetMemRegionSize(MEMREGION_APPLICATION)>=(100u<<20)){cap=24u<<20;reserve=8u<<20;warm_cap=12u<<20;}
    host.allocate=allocate;host.release=[](void* p){std::free(p);};
    host.ticks=[]()->uint64_t{return svcGetSystemTick();};host.ticks_per_ms=uint64_t(SYSCLOCK_ARM11)/1000;
    host.memory=[](char* out,std::size_t n){std::snprintf(out,n," heapFreeKiB=%u linearFreeKiB=%u",
        unsigned(heap_free()/1024),unsigned(linearSpaceFree()/1024));};
    host.store_read=store_read;host.store_write=store_write;
    std::printf("Preload budget capKiB=%u reserveKiB=%u warmCapKiB=%u sets=%u refs=%u soundFiles=%u\n",unsigned(cap/1024),
        unsigned(reserve/1024),unsigned(warm_cap/1024),unsigned(packed_preload::section.sets),
        unsigned(packed_preload::section.refs),unsigned(packed_preload::section.sound_files));
}
}
inline bool mount(const char* path){
    if(mounted||!path||std::strlen(path)>=sizeof(mounted_path))return false;
    std::strcpy(mounted_path,path);
    if(AddDevice(&device)<0){mounted_path[0]=0;return false;}mounted=true;
    if(!std::strncmp(path,"sdmc:/",6) && R_SUCCEEDED(FSUSER_OpenFileDirectly(&shared_handle,ARCHIVE_SDMC,
       fsMakePath(PATH_EMPTY,""),fsMakePath(PATH_ASCII,path+5),FS_OPEN_READ,0)))shared_read=read_shared;
    else{shared_handle=0;std::printf("Package shared handle unavailable: one SD open per file\n");}
    preload_3ds::configure();
    return true;
}
inline void unmount(){
    if(!mounted||live_streams)return;
    RemoveDevice("s64:");mounted=false;mounted_path[0]=0;
    if(shared_read){shared_read=nullptr;FSFILE_Close(shared_handle);shared_handle=0;}
}
} // namespace packed_assets

// ---- game-side API (game_runtime.cpp declares these weak) --------------------
struct Sm64dsPackageIo {uint32_t sd_reads,sd_bytes,ram_reads,ram_bytes,play_sd_reads,play_sd_bytes,misses,phase;};
// Every scene change (game thread, before the scene's own loading): a level
// scene preloads its set; any other scene ends gameplay accounting.
extern "C" void sm64ds_package_scene(unsigned next_scene,int level){
    if(!packed_assets::mounted)return;
    if(next_scene==3)packed_preload::enter(level);else packed_preload::leave();
}
// End of the level load window: the native banks to upload before play, as
// bank numbers (| 0x80000000 for image banks .nim), bytes in *bytes.
extern "C" unsigned sm64ds_package_level_ready(uint32_t* ids,unsigned max,unsigned* bytes){
    *bytes=0;if(!packed_assets::mounted||packed_preload::phase.load()!=packed_preload::load)return 0;
    static uint16_t banks[512];uint32_t total=0;
    const uint32_t n=packed_preload::ready(banks,max<512?max:512,uint32_t(packed_assets::preload_3ds::warm_cap),total);
    unsigned out=0;
    for(uint32_t i=0;i<n;++i){const char* path=packed_native::path(banks[i]); // native/NNNNN.nmd|nim
        ids[out++]=uint32_t(std::strtoul(path+7,nullptr,10))|(path[14]=='i'?0x80000000u:0u);}
    *bytes=total;return out;
}
extern "C" void sm64ds_package_level_play(){if(packed_assets::mounted)packed_preload::begin_play();}
extern "C" void sm64ds_package_io(Sm64dsPackageIo* out){
    const auto& io=packed_preload::io;
    *out={io.sd_reads.load(),io.sd_bytes.load(),io.ram_reads.load(),io.ram_bytes.load(),io.play_sd_reads.load(),
          io.play_sd_bytes.load(),io.misses.load(),uint32_t(packed_preload::phase.load())};
}
