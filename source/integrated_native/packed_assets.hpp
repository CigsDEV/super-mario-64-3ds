#pragma once
// Versioned, read-only packed filesystem (data.sm64ds, format SM64DSP3; layout
// documented in tools/sm64ds_packer/core.py). Companion payload order is the
// pinned manifest; the native renderer banks follow in an indexed section
// (packed_native.hpp), then the level preload section (packed_preload.hpp).
// No archive-controlled paths or lengths reach the filesystem or game
// allocator. SM64DSP1/SM64DSP2 packages are rejected (re-extract).
#include "rom_bootstrap.hpp"
#include "packed_native.hpp"
#include "packed_preload.hpp"
#include <array>
#ifdef __3DS__
#include <3ds/allocator/linear.h>
#endif
#include <fcntl.h>
#include "rom_discovery.hpp"
namespace packed_assets {
inline constexpr uint32_t header_bytes=128;
inline constexpr std::size_t count=rom_install_manifest::file_count;
inline constexpr auto offsets=[](){std::array<uint32_t,count> out{};uint32_t at=header_bytes;
    for(std::size_t i=0;i<count;++i){out[i]=at;at+=rom_install_manifest::files[i].size;}return out;}();
inline uint32_t u32(const unsigned char* p){return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
inline uint64_t u64(const unsigned char* p){return u32(p)|(uint64_t(u32(p+4))<<32);}
// The native section starts at the first 512-byte boundary after the payload.
inline constexpr uint64_t native_offset=packed_native::align(header_bytes+rom_install_manifest::total_bytes);
inline constexpr uint64_t native_min_bytes=packed_native::header_bytes+uint64_t(native_bank_set::count)*packed_native::record_bytes;
enum class Header { ok, legacy, legacy_v2, other_build, invalid };
// Header (128 bytes): magic, version 3, member count, payload bytes, schema id,
// metadata sha256, native offset u64 @104, native bytes u64 @112, bank count
// u32 @120, preload section bytes u32 @124. The preload section starts at the
// first 512-byte boundary after the native section and ends the file.
// file_size: the package's size on storage.
inline uint64_t preload_offset(const unsigned char* h){return packed_native::align(u64(h+104)+u64(h+112));}
inline Header check_header(const unsigned char* h,std::size_t n,uint64_t file_size){
    if(!h||n!=header_bytes)return Header::invalid;
    if(!std::memcmp(h,"SM64DSP1",8))return Header::legacy;
    if(!std::memcmp(h,"SM64DSP2",8))return Header::legacy_v2;
    if(std::memcmp(h,"SM64DSP3",8))return Header::invalid;
    if(u32(h+8)!=3||u32(h+12)!=count||u64(h+16)!=rom_install_manifest::total_bytes||
       std::memcmp(h+24,rom_install_manifest::schema_id,16)||std::memcmp(h+40,rom_install_manifest::metadata_sha256,64)||
       u32(h+120)!=native_bank_set::count)return Header::other_build;
    const uint64_t bytes=u64(h+112),preload=u32(h+124);
    if(u64(h+104)!=native_offset||bytes<native_min_bytes||bytes>uint64_t(INT32_MAX)||
       preload<packed_preload::header_bytes||preload>packed_preload::header_bytes+packed_preload::max_body||
       file_size!=preload_offset(h)+preload)return Header::invalid;
    return Header::ok;
}
inline bool header_valid(const unsigned char* h,std::size_t n,uint64_t file_size){return check_header(h,n,file_size)==Header::ok;}
inline constexpr char outdated_format[]="Outdated .sm64ds package (SM64DSP1); re-extract data.sm64ds with the current converter";
inline constexpr char outdated_format_v2[]="Outdated .sm64ds package (SM64DSP2, no level preload section); re-extract data.sm64ds with the current converter";
inline constexpr char outdated_build[]="Outdated .sm64ds package made for another game build; re-convert with the current converter";
inline bool extension(const char* name){
    if(!name)return false;
    const auto n=std::strlen(name);if(n<7)return false;
    const char* p=name+n-7;const char* expected=".sm64ds";
    for(unsigned i=0;i<7;++i){char c=p[i];if(c>='A'&&c<='Z')c=char(c-'A'+'a');if(c!=expected[i])return false;}return true;
}
inline int lookup(const char* path){
    if(!path||!rom_bootstrap::detail::safe_relative(path))return -1;
    std::size_t lo=0,hi=count;
    while(lo<hi){const auto mid=lo+(hi-lo)/2;const int cmp=std::strcmp(path,rom_install_manifest::files[mid].path);
        if(!cmp)return int(mid);
        if(cmp<0)hi=mid;else lo=mid+1;}
    return -1;
}
inline rom_discovery::Result next(const char* directory,const char* after=""){
    rom_discovery::Result out;
    try{
        rom_discovery::detail::Directory dir;dir.handle=::opendir(directory);
        if(!dir.handle){rom_discovery::detail::error(out,rom_discovery::Failure::Directory,"Open package directory",directory,errno);return out;}
        boot_memory::String path(directory);path+='/';const auto prefix=path.size();
        for(;;){errno=0;const dirent* entry=::readdir(dir.handle);
            if(!entry){if(errno)rom_discovery::detail::error(out,rom_discovery::Failure::Directory,"Read package directory",directory,errno);break;}
            if(!extension(entry->d_name))continue;
            path.resize(prefix);path+=entry->d_name;
            struct stat st{};if(::lstat(path.c_str(),&st)){if(errno==ENOENT)continue;
                rom_discovery::detail::error(out,rom_discovery::Failure::Directory,"Inspect package",path.c_str(),errno);return out;}
            if(!S_ISREG(st.st_mode))continue;
            ++out.nds_files;
            if((!after||std::strcmp(path.c_str(),after)>0)&&(!out.found||path<out.path)){out.path=path;out.found=true;}
        }
        if(!dir.close())rom_discovery::detail::error(out,rom_discovery::Failure::Directory,"Close package directory",directory,errno);
        return out;
    }catch(const std::bad_alloc&){rom_discovery::detail::error(out,rom_discovery::Failure::Memory,"Package discovery memory",directory,ENOMEM);return out;}
}
inline std::array<uint32_t,count> small_offsets{};
inline unsigned char* small_bytes=nullptr;
inline char small_path[1024]{};
inline constexpr size_t small_budget=768*1024;
inline bool small_ready=false;
inline bool cache_member(const char* path, size_t size){
    constexpr char prefix[]="extracted/dsd/files/data/";
    if(!size||std::strncmp(path,prefix,sizeof(prefix)-1))return false;
    const char* name=path+sizeof(prefix)-1;
    // These repeatedly loaded members fit in the unused space of the 768 KiB
    // allocation. The Old SD opening and eight distinct level logs name them.
    if(size>512 && size<=11106){
        static constexpr const char* frequent[]={
            "2D_cad/d_2d_btm_icon_ncg.bin",
            "player/ed_kiss_wait.bca","player/wario_metal_model.bmd","player/b_mario_all.bmd",
            "player/Y_lie_wait.bca","player/Y_op_sit_to_stand.bca",
            "enemy/bombhei/bombhei.bmd","normal_obj/obj_cannon/houdai.bmd",
            "normal_obj/obj_power_flower/p_flower_open.bmd","normal_obj/obj_power_flower/p_flower_close.bmd"
        };
        for(const auto* member:frequent)if(!std::strcmp(name,member))return true;
    }
    // The native runtime gives the second core to audio. These tiny player
    // animations and interface files would otherwise be read again at level entry.
    if(!std::strncmp(name,"player/",7)||!std::strncmp(name,"2D_cad/",7))return size<=512;
    if(!std::strncmp(name,"sound/",6))return false;
    return size<=2400||(size<=4096&&!std::strncmp(name,"wipe/",5));
}
inline char package_path[1024]{};
inline void install_preload_host();
inline void verified_path(const char* path){
    small_path[0]=0;
    if(small_ready&&std::strlen(path)<sizeof small_path)std::strcpy(small_path,path);
}
inline rom_bootstrap::Result verify(const char* path,rom_bootstrap::Callback callback=nullptr,void* context=nullptr){
    rom_bootstrap::Result out;
    if(!std::strcmp(path,small_path))small_path[0]=0;
    // The manifest pins every member. Once verified, payloads and offsets stay
    // immutable for all open streams, including during another verification.
    const bool populate=!small_ready;
    if(populate)small_offsets.fill(0);
    size_t used=0;
    try{
        rom_bootstrap::detail::FileHandle file;file.file=std::fopen(path,"rb");
        if(!file.file){out.error="Cannot open .sm64ds package";return out;}
        struct stat st{};
        if(::fstat(::fileno(file.file),&st)||!S_ISREG(st.st_mode)||st.st_size<0||
           uint64_t(st.st_size)<header_bytes){out.error="Incorrect .sm64ds package size";return out;}
        const uint64_t file_size=uint64_t(st.st_size);
        // BUILD121: large direct reads across members. Member-sized freads
        // through the small default stdio buffer cost one SD request per
        // block: 28 s per boot on an Old 3DS (0.55 MB/s). Every member's CRC
        // is still checked.
        std::setvbuf(file.file,nullptr,_IONBF,0);
        unsigned char header[header_bytes];
        if(std::fread(header,1,sizeof header,file.file)!=sizeof header){out.error="Cannot read complete .sm64ds package";return out;}
        switch(check_header(header,sizeof header,file_size)){
            case Header::ok:break;
            case Header::legacy:out.error=outdated_format;return out;
            case Header::legacy_v2:out.error=outdated_format_v2;return out;
            case Header::other_build:out.error=outdated_build;return out;
            default:out.error="Incompatible .sm64ds package header";return out;
        }
        // Native index first, so a package for another build fails in
        // milliseconds. The banks themselves are checked when first read.
        struct Table {unsigned char* data=nullptr;~Table(){std::free(data);}} table,preload;
        unsigned char preload_header[packed_preload::header_bytes];
        const uint32_t preload_body=u32(header+124)-packed_preload::header_bytes;
        {
            const auto table_bytes=std::size_t(native_bank_set::count)*packed_native::record_bytes;
            unsigned char section[packed_native::header_bytes];
            table.data=static_cast<unsigned char*>(std::malloc(table_bytes));
            if(!table.data){out.error="Insufficient memory for .sm64ds package";return out;}
            if(std::fseek(file.file,long(native_offset),SEEK_SET)||std::fread(section,1,sizeof section,file.file)!=sizeof section||
               std::fread(table.data,1,table_bytes,file.file)!=table_bytes||std::fseek(file.file,long(header_bytes),SEEK_SET)){
                out.error="Cannot read complete .sm64ds package";return out;}
            switch(packed_native::validate(section,table.data,native_bank_set::count,native_offset,u64(header+112),
                                           native_bank_set::sha256,native_bank_set::count)){
                case packed_native::Check::ok:break;
                case packed_native::Check::other_build:out.error=outdated_build;return out;
                default:out.error="Damaged .sm64ds package; recreate it on your computer";return out;
            }
            // Level preload section (~20 KB): kept in RAM while mounted.
            preload.data=static_cast<unsigned char*>(std::malloc(preload_body?preload_body:1));
            if(!preload.data){out.error="Insufficient memory for .sm64ds package";return out;}
            if(std::fseek(file.file,long(preload_offset(header)),SEEK_SET)||
               std::fread(preload_header,1,sizeof preload_header,file.file)!=sizeof preload_header||
               std::fread(preload.data,1,preload_body,file.file)!=preload_body||std::fseek(file.file,long(header_bytes),SEEK_SET)){
                out.error="Cannot read complete .sm64ds package";return out;}
            if(!packed_preload::validate(preload_header,preload.data,preload_body,uint32_t(count),native_bank_set::count,
                   [](uint32_t i){return rom_install_manifest::files[i].size;},
                   [](const unsigned char* p,std::size_t n){return dsp_bootstrap::sha256(p,n);})){
                out.error="Damaged .sm64ds package; recreate it on your computer";return out;}
        }
        if(populate&&!small_bytes){
#ifdef __3DS__
            small_bytes=static_cast<unsigned char*>(linearAlloc(small_budget));
#else
            small_bytes=static_cast<unsigned char*>(std::malloc(small_budget));
#endif
        }
        std::array<unsigned char,rom_bootstrap::detail::buffer_bytes> fallback{};
        constexpr std::size_t large=512*1024;
        struct Block {unsigned char* data=nullptr;~Block(){std::free(data);}} block;
        block.data=static_cast<unsigned char*>(std::malloc(large));
        unsigned char* const buffer=block.data?block.data:fallback.data();
        const std::size_t capacity=block.data?large:fallback.size();
        uint64_t done=0,unread=rom_install_manifest::total_bytes;std::size_t have=0,at=0;
        for(std::size_t i=0;i<count;++i){const auto& entry=rom_install_manifest::files[i];uint32_t left=entry.size,crc=0xffffffffu;
            if(i&&std::strcmp(rom_install_manifest::files[i-1].path,entry.path)>=0){out.error="Invalid packed manifest order";return out;}
            const bool retain=populate&&small_bytes&&left<=small_budget-used&&cache_member(entry.path,left);
            if(retain)small_offsets[i]=uint32_t(used+1);
            while(left){
                if(at==have){
                    const auto want=std::size_t(unread<capacity?unread:capacity);
                    if(!want||std::fread(buffer,1,want,file.file)!=want){out.error="Cannot read complete .sm64ds package";return out;}
                    unread-=want;have=want;at=0;
                }
                const auto n=std::size_t(left)<have-at?std::size_t(left):have-at;
                if(retain){std::memcpy(small_bytes+used,buffer+at,n);used+=n;}
                crc=rom_bootstrap::detail::crc_update(crc,buffer+at,n);at+=n;done+=n;left-=uint32_t(n);
                if(at==have&&!rom_bootstrap::detail::notify(callback,context,out,"verify-cache",done,rom_install_manifest::total_bytes,unsigned(i),unsigned(count)))return out;}
            if((crc^0xffffffffu)!=entry.crc32){out.error="Damaged .sm64ds package; recreate it on your computer";return out;}
        }
        {   // Zero gap up to the native section (< 512 bytes).
            unsigned char gap[packed_native::alignment];
            const auto bytes=std::size_t(native_offset-header_bytes-rom_install_manifest::total_bytes);
            if(std::fread(gap,1,bytes,file.file)!=bytes){out.error="Cannot read complete .sm64ds package";return out;}
            for(std::size_t i=0;i<bytes;++i)if(gap[i]){out.error="Damaged .sm64ds package; recreate it on your computer";return out;}
        }
        if(!file.close(out,path))return out;
        if(!packed_native::install(table.data,native_bank_set::count)){table.data=nullptr;
            out.error="Cannot mount the .sm64ds native index";return out;}
        table.data=nullptr;
        if(!packed_preload::install(preload.data,preload_body,preload_header)){preload.data=nullptr;
            out.error="Cannot mount the .sm64ds preload section";return out;}
        preload.data=nullptr;
        if(std::strlen(path)<sizeof package_path)std::strcpy(package_path,path);
        install_preload_host();
        if(populate&&small_bytes)small_ready=true;
        verified_path(path);
        out.ok=true;out.reused=unsigned(count);out.root="s64:";return out;
    }catch(const std::bad_alloc&){out.error="Insufficient memory for .sm64ds package";return out;}
}
// Optional reader of the mounted package at absolute offsets, safe to call
// from several threads (3DS: one SD file handle, packed_assets_3ds.hpp). With
// it, opening a member costs no SD open; without it each stream opens the file.
using SharedRead=std::size_t(*)(uint64_t offset,void* output,std::size_t amount);
inline SharedRead shared_read=nullptr;
// ---- level preload hooks (packed_preload.hpp) --------------------------------
// Members kept by the boot cache (small_bytes) are never preloaded again.
inline bool preload_resolve(uint16_t ref,packed_preload::Unit& unit){
    const auto kind=packed_preload::ref_kind(ref),index=packed_preload::ref_index(ref);
    if(kind==packed_preload::kind_member){
        if(index>=count||(small_ready&&small_offsets[index]))return false;
        unit.offset=offsets[index];unit.size=rom_install_manifest::files[index].size;unit.crc=rom_install_manifest::files[index].crc32;return true;
    }
    if(kind==packed_preload::kind_bank){
        if(index>=packed_native::index.count||packed_native::status(index)==packed_native::damaged)return false;
        unit.offset=packed_native::offset(index);unit.size=packed_native::size(index);unit.crc=packed_native::crc32(index);return true;
    }
    return false;
}
inline std::size_t preload_read(uint64_t offset,void* output,std::size_t amount){
    if(shared_read)return shared_read(offset,output,amount);
    std::FILE* f=std::fopen(package_path,"rb");if(!f)return 0;
    const bool placed=!std::fseek(f,long(offset),SEEK_SET);
    const auto got=placed?std::fread(output,1,amount,f):0;std::fclose(f);return got;
}
inline void preload_describe(uint16_t ref,char* out,std::size_t n){
    const auto kind=packed_preload::ref_kind(ref),index=packed_preload::ref_index(ref);
    constexpr char files[]="extracted/dsd/";
    if(kind==packed_preload::kind_member&&index<count){const char* path=rom_install_manifest::files[index].path;
        if(!std::strncmp(path,files,sizeof files-1))path+=sizeof files-1;
        std::snprintf(out,n,"%s",path);}
    else if(kind==packed_preload::kind_bank&&index<packed_native::index.count)std::snprintf(out,n,"%.32s",packed_native::path(index));
    else if(kind==packed_preload::kind_sound)std::snprintf(out,n,"sound_data.sdat#%u",unsigned(index));
    else std::snprintf(out,n,"ref-%04x",unsigned(ref));
}
inline void install_preload_host(){
    auto& host=packed_preload::host;
    host.resolve=preload_resolve;host.read=preload_read;host.describe=preload_describe;
    host.verified=[](uint16_t ref,bool ok){if(packed_preload::ref_kind(ref)==packed_preload::kind_bank)packed_native::mark(packed_preload::ref_index(ref),ok);};
    host.identity=native_bank_set::sha256;
}
// Each open has an independent position, so game/prefetch threads never
// share a seek position. Only constant metadata and the mounted path are global.
struct Stream {
    std::FILE* file=nullptr;uint32_t base=0,size=0;int64_t position=0;bool shared=false;const unsigned char* cached=nullptr;
    // Native bank streams: index into packed_native, and the CRC of the
    // contiguous prefix [0,crc_done) read so far while the bank is unchecked.
    int32_t bank=-1;uint32_t crc=0xffffffffu,crc_done=0;
    int32_t member=-1; // companion member index (preload accounting)
    bool open_native(const char* archive,unsigned index){
        if(index>=packed_native::index.count||file||shared)return false;
        if(packed_native::status(index)==packed_native::damaged){errno=EIO;return false;}
        if(shared_read)shared=true;
        else{file=std::fopen(archive,"rb");if(!file)return false;}
        base=packed_native::offset(index);size=packed_native::size(index);position=0;
        bank=int32_t(index);crc=0xffffffffu;crc_done=0;packed_preload::opened(-1,int(index));return true;
    }
    bool open(const char* archive,unsigned index){
        if(index>=count||file||shared)return false;
        if(small_ready&&small_offsets[index]&&std::strcmp(archive,small_path)==0){cached=small_bytes+small_offsets[index]-1;shared=true;}
        else if(shared_read)shared=true;
        else{file=std::fopen(archive,"rb");if(!file)return false;}
        base=offsets[index];size=rom_install_manifest::files[index].size;position=0;member=int32_t(index);
        packed_preload::opened(int(index),-1);return true;
    }
    int close(){cached=nullptr;shared=false;bank=-1;member=-1;auto* old=file;file=nullptr;return old?std::fclose(old):0;}
    int64_t seek(int64_t value,int whence){
        int64_t origin;if(whence==SEEK_SET)origin=0;else if(whence==SEEK_CUR)origin=position;else if(whence==SEEK_END)origin=size;else return -1;
        // Bound logical offsets to signed 32-bit newlib off_t, without overflow.
        if(value < -origin || value > INT32_MAX-origin)return -1;
        position=origin+value;return position;
    }
    // The unit a read of this stream belongs to (preload accounting).
    uint16_t unit(int64_t at) const{
        using namespace packed_preload;
        if(bank>=0)return make_ref(kind_bank,uint16_t(bank));
        if(member>=0&&uint32_t(member)==section.sound_member){const int file=sound_at(uint32_t(at));if(file>=0)return make_ref(kind_sound,uint16_t(file));}
        return make_ref(kind_member,uint16_t(member<0?0:member));
    }
    // RAM first (level preload), else the SD (counted; a miss during play).
    std::size_t fetch(int64_t at,void* output,std::size_t amount){
        const uint64_t absolute=uint64_t(base)+uint64_t(at);
        if(packed_preload::copy(absolute,output,amount))return amount;
        std::size_t got;
        if(shared)got=shared_read(absolute,output,amount);
        else if(std::fseek(file,long(absolute),SEEK_SET)){errno=EIO;return 0;}
        else got=std::fread(output,1,amount,file);
        packed_preload::sd_read(unit(at),got);
        return got;
    }
    // A reader that seeks inside an unchecked bank gets the whole bank checked first.
    bool check_bank(){
        unsigned char local[4096];
        struct Scratch {unsigned char* data=nullptr;~Scratch(){std::free(data);}} scratch;
        scratch.data=static_cast<unsigned char*>(std::malloc(64*1024));
        unsigned char* const buffer=scratch.data?scratch.data:local;const std::size_t capacity=scratch.data?64*1024:sizeof local;
        uint32_t state=0xffffffffu,done=0;
        while(done<size){const auto want=std::size_t(size-done)<capacity?std::size_t(size-done):capacity;
            const auto got=fetch(done,buffer,want);if(got!=want){errno=EIO;return false;}
            state=rom_bootstrap::detail::crc_update(state,buffer,got);done+=uint32_t(got);}
        const bool ok=(state^0xffffffffu)==packed_native::crc32(uint32_t(bank));
        packed_native::mark(uint32_t(bank),ok);return ok;
    }
    std::size_t read(void* output,std::size_t amount){
        if(!file&&!shared){errno=EBADF;return 0;}if(position>=size)return 0;
        const auto available=std::size_t(size-position);if(amount>available)amount=available;
        if(cached){std::memcpy(output,cached+position,amount);position+=amount;
            packed_preload::io.ram_reads.fetch_add(1,std::memory_order_relaxed);packed_preload::io.ram_bytes.fetch_add(uint32_t(amount),std::memory_order_relaxed);
            return amount;}
        if(bank<0){const auto got=fetch(position,output,amount);position+=int64_t(got);return got;}
        auto state=packed_native::status(uint32_t(bank));
        if(state==packed_native::damaged){errno=EIO;return 0;}
        if(state==packed_native::unchecked&&position!=int64_t(crc_done)){
            if(!check_bank()){errno=EIO;return 0;}
            state=packed_native::verified;
        }
        const auto got=fetch(position,output,amount);
        if(state==packed_native::unchecked&&got){
            crc=rom_bootstrap::detail::crc_update(crc,static_cast<const unsigned char*>(output),got);crc_done+=uint32_t(got);
            if(crc_done==size){const bool ok=(crc^0xffffffffu)==packed_native::crc32(uint32_t(bank));
                packed_native::mark(uint32_t(bank),ok);if(!ok){errno=EIO;return 0;}}
        }
        position+=int64_t(got);return got;
    }
};
} // namespace packed_assets
