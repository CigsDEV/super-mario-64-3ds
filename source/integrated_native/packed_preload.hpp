#pragma once
// Level preload of data.sm64ds (SM64DSP3): the preload section and the RAM
// residency behind the s64: device. Layout in tools/sm64ds_packer/core.py.
//
// Section SM64PRE1 (64-byte header + body, after the native banks):
//   header: magic, u32 version 1, u32 member count, u32 sound archive member
//   (0xffffffff: none), u32 sound files, u32 sets, u32 refs, sha256(body).
//   body:   sound files x {u32 offset in the archive member, u32 size, u32 crc32},
//           member count x u16 native bank of that member (bank index + 1, 0: none),
//           pad to 4, sets x {u32 id (0xffff: common, else level), u32 first ref,
//           u32 ref count}, refs x u16 (kind << 12 | index; kind 0 member,
//           1 native bank, 2 sound file), pad to 4.
//
// Runtime (game thread drives, any thread reads):
//   enter(level)  scene change into a level: release the previous level's set,
//                 read common (once) + manifest[level] + learned[level] into
//                 RAM: members, native banks and sound files, sorted by package
//                 offset and read in spans (one SD read per span).
//   load window   the DS level load runs; every member it opens is "followed".
//   ready()       reads the followed members (<= 32 KiB) and their banks into
//                 RAM, returns the native banks to upload before play (followed,
//                 learned, manifest, common), and arms gameplay accounting: from
//                 here an SD read of the package is a preload_miss (logged with
//                 its path, learned for the next visit, persisted at the next
//                 transition).
//   leave()       the level scene ended (star select, menus): no accounting.
// The manifest sets are derived statically from the ROM by the converter
// (tools/sm64ds_packer/level_sets.py); learning is only a safety net.
// Reads served from RAM never touch the SD. Every unit is CRC-checked when it
// is preloaded; banks are then marked verified (no check on first use).
// Portable: host tests drive it with a file-backed Host.
#include "rom_bootstrap.hpp"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef __3DS__
#include <3ds/types.h>
#include <3ds/synchronization.h>
#else
#include <mutex>
#endif

namespace packed_preload {
inline constexpr uint32_t header_bytes=64,version=1,max_body=1u<<20,none=0xffffffffu;
inline constexpr uint32_t common_set=0xffffu,levels=64,learned_per_level=128;
inline constexpr uint16_t kind_member=0,kind_bank=1,kind_sound=2;
inline constexpr uint16_t make_ref(uint16_t kind,uint16_t index){return uint16_t(kind<<12|(index&0xfff));}
inline constexpr uint16_t ref_kind(uint16_t ref){return uint16_t(ref>>12);}
inline constexpr uint16_t ref_index(uint16_t ref){return uint16_t(ref&0xfff);}
inline uint16_t rd16(const unsigned char* p){return uint16_t(p[0]|p[1]<<8);}
inline uint32_t rd32(const unsigned char* p){return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
inline constexpr uint32_t pad4(uint32_t v){return (v+3u)&~3u;}

#ifdef __3DS__
struct Lock {LightLock l;Lock(){LightLock_Init(&l);}void lock(){LightLock_Lock(&l);}void unlock(){LightLock_Unlock(&l);}};
#else
struct Lock {std::mutex m;void lock(){m.lock();}void unlock(){m.unlock();}};
#endif
struct Guard {Lock& l;explicit Guard(Lock& x):l(x){l.lock();}~Guard(){l.unlock();}Guard(const Guard&)=delete;Guard& operator=(const Guard&)=delete;};

// ---- section ---------------------------------------------------------------
struct Section {
    unsigned char* body=nullptr;uint32_t body_bytes=0;
    uint32_t members=0,sound_member=none,sound_files=0,sets=0,refs=0;
    const unsigned char* sound() const{return body;}
    const unsigned char* bank_map() const{return body+sound_files*12;}
    const unsigned char* set_table() const{return bank_map()+pad4(members*2);}
    const unsigned char* ref_table() const{return set_table()+sets*12;}
    // Native bank index of a companion member, or -1.
    int bank_of(uint32_t member) const{
        if(!body||member>=members)return -1;
        const uint16_t v=rd16(bank_map()+member*2);return v?int(v)-1:-1;}
    bool sound_file(uint32_t index,uint32_t& offset,uint32_t& size,uint32_t& crc) const{
        if(!body||index>=sound_files)return false;
        const auto* r=sound()+index*12;
        offset=rd32(r);size=rd32(r+4);crc=rd32(r+8);return size!=0;}
    // Refs of a set (common_set or a level id); nullptr when absent.
    const unsigned char* set(uint32_t id,uint32_t& count) const{
        count=0;if(!body)return nullptr;
        for(uint32_t i=0;i<sets;++i){const auto* s=set_table()+i*12;
            if(rd32(s)==id){count=rd32(s+8);return ref_table()+rd32(s+4)*2;}}
        return nullptr;
    }
};
inline Section section;
inline uint32_t expected_body(uint32_t members,uint32_t sound_files,uint32_t sets,uint32_t refs){
    return sound_files*12+pad4(members*2)+sets*12+pad4(refs*2);
}
// header: 64 bytes; body: body_bytes. member_size(i): companion member sizes.
// sha256: digest function over the body (dsp_bootstrap::sha256 in the game).
template<class MemberSize,class Digest>
inline bool validate(const unsigned char* header,const unsigned char* body,uint32_t body_bytes,
                     uint32_t members,uint32_t banks,MemberSize member_size,Digest digest){
    if(std::memcmp(header,"SM64PRE1",8)||rd32(header+8)!=version||rd32(header+12)!=members)return false;
    const uint32_t sound=rd32(header+16),files=rd32(header+20),sets=rd32(header+24),refs=rd32(header+28);
    if(files>4096||sets>levels+1||refs>(max_body/2)||(sound==none)!=(files==0)||(sound!=none&&sound>=members))return false;
    if(body_bytes!=expected_body(members,files,sets,refs)||body_bytes>max_body)return false;
    const auto sum=digest(body,body_bytes);
    if(std::memcmp(sum.data(),header+32,32))return false;
    Section s;s.body=const_cast<unsigned char*>(body);s.members=members;s.sound_member=sound;s.sound_files=files;s.sets=sets;s.refs=refs;
    const uint32_t sound_size=sound==none?0:member_size(sound);
    for(uint32_t i=0;i<files;++i){const auto* r=s.sound()+i*12;const uint32_t at=rd32(r),n=rd32(r+4);
        if(at>sound_size||n>sound_size-at||(!n&&(at||rd32(r+8))))return false;}
    for(uint32_t i=0;i<members;++i)if(rd16(s.bank_map()+i*2)>banks)return false;
    for(uint32_t i=members*2;i<pad4(members*2);++i)if(s.bank_map()[i])return false;
    uint32_t next=0,previous=0;
    for(uint32_t i=0;i<sets;++i){const auto* t=s.set_table()+i*12;const uint32_t id=rd32(t);
        if((id>=levels&&id!=common_set)||(i&&id<=previous)||rd32(t+4)!=next||rd32(t+8)>refs-next)return false;
        previous=id;next+=rd32(t+8);}
    if(next!=refs)return false;
    for(uint32_t i=0;i<refs;++i){const uint16_t r=rd16(s.ref_table()+i*2);const uint16_t k=ref_kind(r),x=ref_index(r);
        if(k==kind_member?x>=members:k==kind_bank?x>=banks:k==kind_sound?(x>=files||!rd32(s.sound()+x*12+4)):true)return false;}
    for(uint32_t i=refs*2;i<pad4(refs*2);++i)if(s.ref_table()[i])return false;
    return true;
}
// Takes ownership of a malloc'd body that passed validate(). A second mount of
// the same package must reproduce it byte for byte.
inline bool install(unsigned char* body,uint32_t body_bytes,const unsigned char* header){
    if(section.body){const bool same=section.body_bytes==body_bytes&&!std::memcmp(section.body,body,body_bytes);std::free(body);return same;}
    section.body=body;section.body_bytes=body_bytes;section.members=rd32(header+12);section.sound_member=rd32(header+16);
    section.sound_files=rd32(header+20);section.sets=rd32(header+24);section.refs=rd32(header+28);return true;
}

// ---- host hooks -------------------------------------------------------------
struct Unit {uint32_t offset=0,size=0,crc=0;};
struct Host {
    bool (*resolve)(uint16_t ref,Unit& unit)=nullptr;            // absolute package range + crc32; false: skip
    std::size_t (*read)(uint64_t offset,void* out,std::size_t n)=nullptr; // package bytes (SD)
    void* (*allocate)(std::size_t n)=nullptr;                     // budgeted; nullptr when over budget
    void (*release)(void* p)=nullptr;
    void (*verified)(uint16_t ref,bool ok)=nullptr;               // banks: index state
    void (*describe)(uint16_t ref,char* out,std::size_t n)=nullptr; // package path for logs
    uint64_t (*ticks)()=nullptr;uint64_t ticks_per_ms=1;
    void (*memory)(char* out,std::size_t n)=nullptr;              // " heapFree=.. linearFree=.." for logs
    bool (*store_read)(void* out,std::size_t n)=nullptr;          // learned lists (SD file)
    bool (*store_write)(const void* data,std::size_t n)=nullptr;
    const unsigned char* identity=nullptr;                        // 32 bytes: bank-set id of this build
};
inline Host host;

// ---- counters ---------------------------------------------------------------
enum Phase : int {boot=0,menu=1,load=2,play=3};
struct Counters {
    std::atomic<uint32_t> sd_reads{0},sd_bytes{0},ram_reads{0},ram_bytes{0};
    std::atomic<uint32_t> play_sd_reads{0},play_sd_bytes{0},misses{0},preload_bytes{0};
};
inline Counters io;
inline std::atomic<int> phase{boot},level{-1};

// ---- RAM residency ----------------------------------------------------------
enum Group : uint8_t {group_common=1,group_level=2};
struct Entry {uint32_t offset,size;unsigned char* data;uint16_t ref;uint8_t group;};
inline Lock lock;          // entries, follow, learned and miss bookkeeping
inline Entry* entries=nullptr;inline uint32_t entry_count=0,entry_capacity=0;
inline std::size_t resident_bytes[3]{};
// First entry whose end is beyond `at` (sorted, non-overlapping).
inline uint32_t lower(uint64_t at){
    uint32_t lo=0,hi=entry_count;
    while(lo<hi){const uint32_t mid=lo+(hi-lo)/2;if(uint64_t(entries[mid].offset)+entries[mid].size<=at)lo=mid+1;else hi=mid;}
    return lo;
}
inline bool overlaps_locked(uint32_t offset,uint32_t size){
    const uint32_t i=lower(offset);return i<entry_count&&entries[i].offset<uint64_t(offset)+size;
}
inline bool resident(uint32_t offset,uint32_t size){
    Guard g(lock);const uint32_t i=lower(offset);
    return i<entry_count&&entries[i].offset<=offset&&uint64_t(offset)+size<=uint64_t(entries[i].offset)+entries[i].size;
}
// Serves [at, at+n) from RAM when one entry, or a run of back-to-back
// entries, holds all of it (any thread). BUILD165: the DS sound loader reads
// the sound archive in blocks that cross from one preloaded file into the
// next (preload_miss of resident SWARs on every level).
inline bool copy(uint64_t at,void* out,std::size_t n){
    if(!n)return false;
    Guard g(lock);
    if(!entry_count)return false;
    uint32_t i=lower(at);
    if(i>=entry_count||at<entries[i].offset)return false;
    uint64_t end=uint64_t(entries[i].offset)+entries[i].size;
    for(uint32_t k=i+1;end<at+n;++k){
        if(k>=entry_count||entries[k].offset!=end)return false;
        end+=entries[k].size;
    }
    for(uint64_t done=0;done<n;++i){
        const auto& e=entries[i];
        const uint64_t from=at+done-e.offset,take=std::min<uint64_t>(n-done,e.size-from);
        std::memcpy(static_cast<unsigned char*>(out)+done,e.data+from,std::size_t(take));
        done+=take;
    }
    io.ram_reads.fetch_add(1,std::memory_order_relaxed);io.ram_bytes.fetch_add(uint32_t(n),std::memory_order_relaxed);
    return true;
}
inline bool insert_locked(const Entry& item){
    if(entry_count==entry_capacity){
        const uint32_t capacity=entry_capacity?entry_capacity*2:256;
        auto* grown=static_cast<Entry*>(std::realloc(entries,capacity*sizeof(Entry)));
        if(!grown)return false;
        entries=grown;entry_capacity=capacity;
    }
    const uint32_t at=lower(item.offset);
    std::memmove(entries+at+1,entries+at,(entry_count-at)*sizeof(Entry));
    entries[at]=item;++entry_count;resident_bytes[item.group]+=item.size;return true;
}
// Frees a group's entries. Readers copy under the lock, so none is mid-copy.
inline void release_group(uint8_t group){
    Entry* freed=nullptr;uint32_t count=0;
    {
        Guard g(lock);
        freed=static_cast<Entry*>(std::malloc(sizeof(Entry)*(entry_count?entry_count:1)));
        uint32_t kept=0;
        for(uint32_t i=0;i<entry_count;++i){
            if(entries[i].group==group){
                if(freed)freed[count++]=entries[i];else host.release?host.release(entries[i].data):std::free(entries[i].data);
                resident_bytes[group]-=entries[i].size;
            }else entries[kept++]=entries[i];
        }
        entry_count=kept;
    }
    for(uint32_t i=0;i<count;++i){if(host.release)host.release(freed[i].data);else std::free(freed[i].data);}
    std::free(freed);
}

// ---- level bookkeeping ------------------------------------------------------
inline uint16_t learned[levels][learned_per_level]{};
inline uint16_t learned_count[levels]{};
inline bool learned_loaded=false,learned_dirty=false;
inline constexpr std::size_t max_follow=512;
inline constexpr uint32_t follow_max_bytes=32*1024;
inline uint16_t follow_members[max_follow]{};inline uint32_t follow_count=0;
inline unsigned char missed_bits[(3u*4096u)/8u]{};  // per level: units already reported
inline unsigned char warmed_bits[4096u/8u]{};       // banks uploaded before play
inline bool common_loaded=false;
struct Play {uint32_t sd_reads=0,sd_bytes=0,ram_reads=0,ram_bytes=0,misses=0;uint64_t start=0;};
inline Play play_start;
inline unsigned bit_index(uint16_t ref){return unsigned(ref_kind(ref))*4096u+ref_index(ref);}
inline bool test_and_set(unsigned char* bits,unsigned index){
    const unsigned char mask=static_cast<unsigned char>(1u<<(index&7));const bool was=bits[index>>3]&mask;bits[index>>3]|=mask;return was;}
inline void learn_locked(int lvl,uint16_t ref){
    if(lvl<0||lvl>=int(levels))return;
    auto& n=learned_count[lvl];
    for(unsigned i=0;i<n;++i)if(learned[lvl][i]==ref)return;
    if(n<learned_per_level){learned[lvl][n++]=ref;learned_dirty=true;}
}
inline void line(const char* text){std::fputs(text,stdout);}
inline void memory_text(char* out,std::size_t n){out[0]=0;if(host.memory)host.memory(out,n);}
inline uint64_t now(){return host.ticks?host.ticks():0;}
inline unsigned ms(uint64_t ticks){return unsigned(ticks/(host.ticks_per_ms?host.ticks_per_ms:1));}

// Store file: "SM64PLN1", u32 version, identity[32], counts[64] u16, refs[64][128] u16.
struct StoreFile {char magic[8];uint32_t version;unsigned char identity[32];uint16_t count[levels];uint16_t refs[levels][learned_per_level];};
inline bool ref_valid(uint16_t ref){
    const uint16_t k=ref_kind(ref),x=ref_index(ref);
    if(k==kind_sound){uint32_t a,b,c;return section.sound_file(x,a,b,c);}
    Unit u;return (k==kind_member||k==kind_bank)&&host.resolve&&host.resolve(ref,u);
}
inline void load_learned(){
    if(learned_loaded)return;
    learned_loaded=true;
    if(!host.store_read||!host.identity)return;
    auto* file=static_cast<StoreFile*>(std::malloc(sizeof(StoreFile)));if(!file)return;
    if(host.store_read(file,sizeof *file)&&!std::memcmp(file->magic,"SM64PLN1",8)&&file->version==1&&
       !std::memcmp(file->identity,host.identity,32)){
        unsigned refs=0;
        for(unsigned l=0;l<levels;++l){
            const unsigned n=file->count[l]<=learned_per_level?file->count[l]:0;
            for(unsigned i=0;i<n;++i)if(ref_valid(file->refs[l][i])){Guard g(lock);learn_locked(int(l),file->refs[l][i]);++refs;}
        }
        learned_dirty=false;
        char text[96];std::snprintf(text,sizeof text,"Preload learned loaded refs=%u\n",refs);line(text);
    }
    std::free(file);
}
inline void save_learned(){
    if(!learned_dirty||!host.store_write||!host.identity)return;
    auto* file=static_cast<StoreFile*>(std::calloc(1,sizeof(StoreFile)));if(!file)return;
    std::memcpy(file->magic,"SM64PLN1",8);file->version=1;std::memcpy(file->identity,host.identity,32);
    unsigned refs=0;
    {Guard g(lock);std::memcpy(file->count,learned_count,sizeof learned_count);std::memcpy(file->refs,learned,sizeof learned);
     for(unsigned l=0;l<levels;++l)refs+=learned_count[l];
     learned_dirty=false;}
    const bool ok=host.store_write(file,sizeof *file);
    if(!ok){Guard g(lock);learned_dirty=true;}
    char text[96];std::snprintf(text,sizeof text,"Preload learned saved refs=%u ok=%u\n",refs,unsigned(ok));line(text);
    std::free(file);
}

// Reads refs into RAM (game thread); counts loads and skips. The units are
// sorted by package offset and read in spans of neighbours (one SD read per
// span instead of one per unit: small reads cost milliseconds each).
struct LoadStats {uint32_t units=0,bytes=0,skipped=0,skipped_bytes=0,damaged=0,present=0,reads=0;};
inline constexpr uint32_t span_gap=64u*1024u,span_max=512u*1024u;
// keep >= size: bytes held in RAM. BUILD165: a sound file keeps the tail up
// to its 32-byte FAT slot, as the DS sound loader reads whole 32-byte blocks
// (SWARs whose size was not a multiple of 32 missed on every level).
struct Pending {uint32_t offset,size,crc;uint16_t ref;uint32_t keep;};
inline uint32_t keep_bytes(uint16_t ref,const Unit& u){
    if(ref_kind(ref)!=kind_sound)return u.size;
    uint32_t at,size,crc;Unit base;
    if(!section.sound_file(ref_index(ref),at,size,crc)||!host.resolve||
       !host.resolve(make_ref(kind_member,uint16_t(section.sound_member)),base)||base.size<at)return u.size;
    // Never past the archive or into the next file (SDAT files sit in 32-byte slots).
    uint64_t limit=base.size-at;
    for(uint32_t i=0;i<section.sound_files;++i){uint32_t a,b,c;
        if(section.sound_file(i,a,b,c)&&a>at&&a-at<limit)limit=a-at;}
    const uint64_t padded=(uint64_t(u.size)+31u)&~uint64_t(31);
    return uint32_t(padded<limit?padded:limit>u.size?limit:u.size);
}
inline bool resolve_unit(uint16_t ref,Unit& u){
    if(ref_kind(ref)==kind_sound){
        uint32_t at,size,crc;Unit base;
        if(section.sound_member==none||!section.sound_file(ref_index(ref),at,size,crc)||!host.resolve||
           !host.resolve(make_ref(kind_member,uint16_t(section.sound_member)),base))return false;
        u.offset=base.offset+at;u.size=size;u.crc=crc;return true;
    }
    return host.resolve&&host.resolve(ref,u);
}
inline void release_data(void* p){if(host.release)host.release(p);else std::free(p);}
// One unit whose bytes are in `data` (owned): check, then insert.
inline void adopt(const Pending& p,unsigned char* data,bool read,uint8_t group,LoadStats& stats){
    const bool ok=read&&rom_bootstrap::detail::crc(data,p.size)==p.crc;
    if(ref_kind(p.ref)==kind_bank&&read&&host.verified)host.verified(p.ref,ok);
    if(!ok){
        ++stats.damaged;release_data(data);
        char path[64]="?";if(host.describe)host.describe(p.ref,path,sizeof path);
        char text[160];std::snprintf(text,sizeof text,"Preload damaged unit=%s read=%u\n",path,unsigned(read));line(text);return;
    }
    bool inserted;
    {Guard g(lock);inserted=!overlaps_locked(p.offset,p.keep)&&insert_locked(Entry{p.offset,p.keep,data,p.ref,group});}
    if(!inserted){release_data(data);++stats.present;return;}
    ++stats.units;stats.bytes+=p.keep;io.preload_bytes.fetch_add(p.keep,std::memory_order_relaxed);
}
inline void load_refs(const uint16_t* refs,uint32_t n,uint8_t group,LoadStats& stats){
    if(!n)return;
    auto* list=static_cast<Pending*>(std::malloc(n*sizeof(Pending)));
    if(!list)return;
    uint32_t m=0;
    for(uint32_t i=0;i<n;++i){
        Unit u;if(!resolve_unit(refs[i],u)||!u.size)continue;
        const uint32_t keep=keep_bytes(refs[i],u);
        {Guard g(lock);if(overlaps_locked(u.offset,keep)){++stats.present;continue;}}
        Pending p{u.offset,u.size,u.crc,refs[i],keep};
        uint32_t at=m++;  // insertion sort by offset (a few hundred units)
        while(at&&list[at-1].offset>p.offset){list[at]=list[at-1];--at;}
        list[at]=p;
    }
    unsigned char* scratch=nullptr;uint32_t scratch_size=0;
    for(uint32_t i=0;i<m;){
        // Drop duplicates/overlaps inside the list (the same unit twice).
        if(i&&uint64_t(list[i-1].offset)+list[i-1].keep>list[i].offset&&list[i-1].keep){++stats.present;list[i].keep=0;++i;continue;}
        const uint32_t start=list[i].offset;uint64_t end=uint64_t(start)+list[i].keep;uint32_t j=i+1;
        while(j<m&&list[j].offset>=end&&list[j].offset-end<=span_gap&&uint64_t(list[j].offset)+list[j].keep-start<=span_max){
            end=uint64_t(list[j].offset)+list[j].keep;++j;}
        const uint32_t span=uint32_t(end-start);
        if(j==i+1){  // a lone unit: read straight into its own allocation
            auto* data=static_cast<unsigned char*>(host.allocate?host.allocate(list[i].keep):nullptr);
            if(!data){++stats.skipped;stats.skipped_bytes+=list[i].keep;}
            else{++stats.reads;adopt(list[i],data,host.read&&host.read(list[i].offset,data,list[i].keep)==list[i].keep,group,stats);}
            i=j;continue;
        }
        if(scratch_size<span){std::free(scratch);scratch=static_cast<unsigned char*>(std::malloc(span));scratch_size=scratch?span:0;}
        const bool read=scratch&&host.read&&(++stats.reads,host.read(start,scratch,span)==span);
        for(uint32_t k=i;k<j;++k){
            if(!list[k].keep)continue;  // a duplicate dropped above
            auto* data=static_cast<unsigned char*>(host.allocate?host.allocate(list[k].keep):nullptr);
            if(!data){++stats.skipped;stats.skipped_bytes+=list[k].keep;continue;}
            if(read){std::memcpy(data,scratch+(list[k].offset-start),list[k].keep);adopt(list[k],data,true,group,stats);}
            else{++stats.reads;adopt(list[k],data,host.read&&host.read(list[k].offset,data,list[k].keep)==list[k].keep,group,stats);}
        }
        i=j;
    }
    std::free(scratch);std::free(list);
}
inline const uint16_t* set_refs(uint32_t id,uint32_t& n,uint16_t* scratch,uint32_t capacity){
    uint32_t count=0;const unsigned char* raw=section.set(id,count);
    n=0;if(!raw)return scratch;
    for(uint32_t i=0;i<count&&n<capacity;++i)scratch[n++]=rd16(raw+i*2);
    return scratch;
}
inline void summary(const char* why){
    const int lvl=level.load();
    if(phase.load()!=play||lvl<0)return;
    const uint32_t reads=io.play_sd_reads.load()-play_start.sd_reads,bytes=io.play_sd_bytes.load()-play_start.sd_bytes;
    const uint32_t hits=io.ram_reads.load()-play_start.ram_reads,ram=io.ram_bytes.load()-play_start.ram_bytes;
    const uint32_t misses=io.misses.load()-play_start.misses;
    char text[224];std::snprintf(text,sizeof text,
        "Preload play end level=%d reason=%s seconds=%u playSdReads=%u playSdKiB=%u preloadMisses=%u ramReads=%u ramKiB=%u\n",
        lvl,why,ms(now()-play_start.start)/1000,unsigned(reads),unsigned(bytes/1024),unsigned(misses),unsigned(hits),unsigned(ram/1024));
    line(text);
}

// Scene change into a level (game thread, before the DS level load).
inline void enter(int lvl){
    summary("level change");
    const uint64_t start=now();
    load_learned();save_learned();
    const int previous=level.load();
    phase.store(load);
    if(previous!=lvl)release_group(group_level);
    {Guard g(lock);follow_count=0;std::memset(missed_bits,0,sizeof missed_bits);std::memset(warmed_bits,0,sizeof warmed_bits);}
    level.store(lvl);
    static uint16_t scratch[4096];
    char mem[96];
    if(!common_loaded&&section.body){
        common_loaded=true;LoadStats c;uint32_t n=0;const uint64_t t0=now();
        const auto* refs=set_refs(common_set,n,scratch,4096);load_refs(refs,n,group_common,c);
        memory_text(mem,sizeof mem);
        char text[256];std::snprintf(text,sizeof text,"Preload common units=%u KiB=%u ms=%u reads=%u skipped=%u skippedKiB=%u damaged=%u%s\n",
            unsigned(c.units),unsigned(c.bytes/1024),ms(now()-t0),unsigned(c.reads),unsigned(c.skipped),unsigned(c.skipped_bytes/1024),
            unsigned(c.damaged),mem);
        line(text);
    }
    LoadStats s;uint32_t manifest=0,learned_n=0;
    if(lvl>=0&&lvl<int(levels)){
        // Manifest + learned members, native banks and sound files, in one
        // pass over the package: play reads them from RAM (banks too: the
        // renderer re-reads a bank it evicted).
        set_refs(uint32_t(lvl),manifest,scratch,4096-learned_per_level);
        {Guard g(lock);learned_n=learned_count[lvl];std::memcpy(scratch+manifest,learned[lvl],learned_n*sizeof *scratch);}
        load_refs(scratch,manifest+learned_n,group_level,s);
    }
    memory_text(mem,sizeof mem);
    char text[320];std::snprintf(text,sizeof text,
        "Preload level=%d manifest=%u learned=%u units=%u KiB=%u ms=%u reads=%u present=%u skipped=%u skippedKiB=%u damaged=%u residentKiB=%u%s\n",
        lvl,unsigned(manifest),unsigned(learned_n),unsigned(s.units),unsigned(s.bytes/1024),ms(now()-start),unsigned(s.reads),unsigned(s.present),
        unsigned(s.skipped),unsigned(s.skipped_bytes/1024),unsigned(s.damaged),
        unsigned((resident_bytes[group_common]+resident_bytes[group_level])/1024),mem);
    line(text);
}
// The level load window ended (game thread). Followed members are read into
// RAM now (loading time); returns up to `max` native banks to upload before
// play, at most `max_bytes` of bank data, and arms gameplay accounting.
inline uint32_t ready(uint16_t* banks,uint32_t max,uint32_t max_bytes,uint32_t& bytes){
    const uint64_t start=now();bytes=0;
    const int lvl=level.load();
    uint16_t follow[max_follow];uint32_t followed=0;
    {Guard g(lock);followed=follow_count;std::memcpy(follow,follow_members,followed*sizeof *follow);}
    // Members the load read stay in RAM for respawns during play, with the
    // native banks of every followed member (the renderer re-reads a bank it
    // evicted). Larger members (stage geometry/collision, archives) are read
    // once per load.
    uint16_t keep[2*max_follow]{};uint32_t kept=0;
    for(uint32_t i=0;i<followed;++i){Unit u;const uint16_t ref=make_ref(kind_member,follow[i]);
        if(follow[i]!=section.sound_member&&host.resolve&&host.resolve(ref,u)&&u.size<=follow_max_bytes)keep[kept++]=ref;
        const int b=section.bank_of(follow[i]);if(b>=0)keep[kept++]=make_ref(kind_bank,uint16_t(b));}
    LoadStats s;load_refs(keep,kept,group_level,s);
    uint32_t n=0,capped=0;
    auto add=[&](uint16_t ref){
        if(ref_kind(ref)!=kind_bank)return;
        for(uint32_t i=0;i<n;++i)if(banks[i]==ref_index(ref))return;
        Unit u;if(!host.resolve||!host.resolve(ref,u))return;
        if(n==max||bytes+u.size>max_bytes){++capped;return;}
        banks[n++]=ref_index(ref);bytes+=u.size;
    };
    for(uint32_t i=0;i<followed;++i){const int b=section.bank_of(follow[i]);if(b>=0)add(make_ref(kind_bank,uint16_t(b)));}
    if(lvl>=0&&lvl<int(levels)){
        uint16_t mine[learned_per_level];uint32_t m;
        {Guard g(lock);m=learned_count[lvl];std::memcpy(mine,learned[lvl],m*sizeof *mine);}
        for(uint32_t i=0;i<m;++i)add(mine[i]);
        static uint16_t scratch[4096];uint32_t k=0;const auto* refs=set_refs(uint32_t(lvl),k,scratch,4096);
        for(uint32_t i=0;i<k;++i)add(refs[i]);
    }
    {uint32_t k=0;static uint16_t scratch[4096];const auto* refs=set_refs(common_set,k,scratch,4096);for(uint32_t i=0;i<k;++i)add(refs[i]);}
    {Guard g(lock);for(uint32_t i=0;i<n;++i)test_and_set(warmed_bits,banks[i]);}
    char mem[96];memory_text(mem,sizeof mem);
    char text[320];std::snprintf(text,sizeof text,
        "Preload ready level=%d followed=%u units=%u KiB=%u ms=%u reads=%u skipped=%u skippedKiB=%u warmBanks=%u warmKiB=%u capped=%u residentKiB=%u%s\n",
        lvl,unsigned(followed),unsigned(s.units),unsigned(s.bytes/1024),ms(now()-start),unsigned(s.reads),unsigned(s.skipped),
        unsigned(s.skipped_bytes/1024),unsigned(n),unsigned(bytes/1024),unsigned(capped),
        unsigned((resident_bytes[group_common]+resident_bytes[group_level])/1024),mem);
    line(text);
    return n;
}
// Gameplay starts (after the banks were uploaded).
inline void begin_play(){
    play_start.sd_reads=io.play_sd_reads.load();play_start.sd_bytes=io.play_sd_bytes.load();
    play_start.ram_reads=io.ram_reads.load();play_start.ram_bytes=io.ram_bytes.load();play_start.misses=io.misses.load();
    play_start.start=now();
    phase.store(play);
}
// The level scene ended (game thread). The level's RAM set stays for a
// re-entry from the star select; another level releases it.
inline void leave(){
    summary("scene change");
    if(phase.load()!=boot)phase.store(menu);
    save_learned();
}

// ---- device hooks (any thread) ----------------------------------------------
// A stream of the package opened a member or a bank.
inline void opened(int member,int bank){
    const int p=phase.load(std::memory_order_relaxed);
    if(p==load&&member>=0){
        Guard g(lock);
        for(uint32_t i=0;i<follow_count;++i)if(follow_members[i]==uint16_t(member))return;
        if(follow_count<max_follow)follow_members[follow_count++]=uint16_t(member);
    }else if(p==play&&bank>=0){
        // A bank neither uploaded before play nor in RAM: preload it next time.
        const uint16_t ref=make_ref(kind_bank,uint16_t(bank));Unit u;
        if(host.resolve&&host.resolve(ref,u)&&resident(u.offset,u.size))return;
        Guard g(lock);if(!(warmed_bits[unsigned(bank)>>3]&(1u<<(unsigned(bank)&7))))learn_locked(level.load(),ref);
    }
}
// The device read [at, at+n) of `ref` from the SD (n: bytes read).
inline void sd_read(uint16_t ref,std::size_t n){
    io.sd_reads.fetch_add(1,std::memory_order_relaxed);io.sd_bytes.fetch_add(uint32_t(n),std::memory_order_relaxed);
    if(phase.load(std::memory_order_relaxed)!=play)return;
    io.play_sd_reads.fetch_add(1,std::memory_order_relaxed);io.play_sd_bytes.fetch_add(uint32_t(n),std::memory_order_relaxed);
    const int lvl=level.load();bool first,evicted;
    {Guard g(lock);first=!test_and_set(missed_bits,bit_index(ref));
     // The sound archive is preloaded per file: a read outside its files
     // (headers) is reported but the whole archive is never learned.
     // A bank uploaded before play and read again was evicted by the
     // renderer: a real SD read, but nothing to add to the warm list.
     const bool archive=ref_kind(ref)==kind_member&&ref_index(ref)==section.sound_member;
     evicted=ref_kind(ref)==kind_bank&&(warmed_bits[ref_index(ref)>>3]&(1u<<(ref_index(ref)&7)));
     if(first&&!archive&&!evicted){learn_locked(lvl,ref);
        if(ref_kind(ref)==kind_member){const int b=section.bank_of(ref_index(ref));if(b>=0)learn_locked(lvl,make_ref(kind_bank,uint16_t(b)));}}}
    if(!first)return;
    io.misses.fetch_add(1,std::memory_order_relaxed);
    char path[64]="?";if(host.describe)host.describe(ref,path,sizeof path);
    Unit u{};if(ref_kind(ref)==kind_sound){uint32_t a,c;section.sound_file(ref_index(ref),a,u.size,c);}else if(host.resolve)host.resolve(ref,u);
    char text[200];std::snprintf(text,sizeof text,"preload_miss level=%d path=%s bytes=%u reason=%s\n",lvl,path,unsigned(u.size),
        evicted?"evicted":"unlisted");line(text);
}
// Sound file containing a byte of the sound archive member (relative offset), or -1.
inline int sound_at(uint32_t relative){
    for(uint32_t i=0;i<section.sound_files;++i){uint32_t at,size,crc;
        if(section.sound_file(i,at,size,crc)&&relative>=at&&relative-at<size)return int(i);}
    return -1;
}
} // namespace packed_preload
