#include "packed_assets.hpp"
#include <cstdlib>
#include <new>
#include <unistd.h>
static unsigned checks=0;
static bool forbid_new=false;
void* operator new(std::size_t n){if(forbid_new)std::abort();if(void* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{std::free(p);}void operator delete[](void* p)noexcept{std::free(p);}
void operator delete(void* p,std::size_t)noexcept{std::free(p);}void operator delete[](void* p,std::size_t)noexcept{std::free(p);}
static void check(bool ok,const char* message){++checks;if(!ok){std::fprintf(stderr,"FAIL %u %s\n",checks,message);std::abort();}}
static bool cancel(const rom_bootstrap::Progress&,void*){return false;}
int main(int argc,char** argv){
    if(argc==2){const auto result=packed_assets::verify(argv[1]);std::printf("%s\n",result.ok?"accepted":result.error.c_str());return result.ok?0:2;}
    check(argc==3,"usage PACKAGE CANONICAL_REPO");forbid_new=true;const auto baseline=boot_memory::statistics();
    check(packed_assets::extension("Mário.SM64DS")&&!packed_assets::extension("foo.sm64ds.part"),"extension");
    check(packed_assets::lookup("../build/assets/files.tsv")==-1,"traversal refused");
    {const auto result=packed_assets::verify(argv[1]);check(result.ok,result.error.c_str());check(result.root=="s64:","mounted asset root");}
    {const auto result=packed_assets::verify(argv[1],cancel);check(!result.ok&&result.error.find("Cancelled during")==0,"cancel verification");}
    {const auto result=packed_assets::verify(argv[1]);check(result.ok,"verify after cancellation");}
    // These two small cartridge files are repeatedly opened at level entry on Old 3DS.
    for(const char* path:{"extracted/dsd/files/data/player/n_carry_pose.bca",
                          "extracted/dsd/files/data/2D_cad/d_2d_op_bg_cl_ncl.bin"}){
        const int index=packed_assets::lookup(path);
        packed_assets::Stream stream;
        check(index>=0 && stream.open(argv[1],unsigned(index)) && stream.cached,
              "small player animation and interface palette resident after verification");
        check(stream.close()==0,"close resident member");
    }
    unsigned cached_members=0,cached_bytes=0;
    unsigned char a[8192],b[8192];
    for(unsigned i=0;i<packed_assets::count;++i){
        const auto& entry=rom_install_manifest::files[i];check(packed_assets::lookup(entry.path)==int(i),"lookup all entries");
        packed_assets::Stream stream{},other{};check(stream.open(argv[1],i)&&other.open(argv[1],i),"two independent streams");
        check(bool(stream.cached)==packed_assets::cache_member(entry.path,entry.size),
              "all eligible members fit together in the fixed cache");
        if(stream.cached){++cached_members;cached_bytes+=entry.size;
            check(packed_assets::cache_member(entry.path,entry.size)&&stream.cached==other.cached,"shared immutable cached payload");}
        char path[2048];std::snprintf(path,sizeof(path),"%s/%s",argv[2],entry.path);auto* file=std::fopen(path,"rb");check(file,"open canonical file");
        uint32_t done=0;
        while(done<entry.size){const auto size=entry.size-done<sizeof(a)?entry.size-done:sizeof(a);
            check(stream.read(a,sizeof(a))==size&&std::fread(b,1,size,file)==size&&!std::memcmp(a,b,size),"all member bytes match canonical");done+=uint32_t(size);}
        check(stream.read(a,1)==0,"EOF stops at member boundary");
        check(stream.seek(-1,SEEK_SET)==-1&&stream.seek(INT64_MAX,SEEK_CUR)==-1,"negative and overflow seek rejected");
        check(stream.seek(0,SEEK_END)==entry.size&&stream.seek(1,SEEK_END)==entry.size+1&&stream.read(a,1)==0,"seek beyond EOF read zero");
        if(entry.size){check(other.read(a,1)==1,"second stream position independent");check(stream.seek(-1,SEEK_END)==entry.size-1&&stream.read(a,2)==1,"last byte isolated");}
        check(!std::fclose(file)&&!stream.close()&&!other.close(),"all streams close");
    }
    // Shared reader (3DS: one SD handle): members read at package offsets match too.
    check(cached_members>0&&cached_bytes<=packed_assets::small_budget,"bounded level asset cache populated");
    std::printf("cached %u members, %u bytes\n",cached_members,cached_bytes);
    static int shared_fd=-1;shared_fd=::open(argv[1],O_RDONLY);check(shared_fd>=0,"open shared package");
    packed_assets::shared_read=[](uint64_t offset,void* output,std::size_t amount)->std::size_t{
        const auto got=::pread(shared_fd,output,amount,off_t(offset));return got<0?0:std::size_t(got);};
    for(unsigned i=0;i<packed_assets::count;++i){
        const auto& entry=rom_install_manifest::files[i];
        packed_assets::Stream stream{},other{};check(stream.open(argv[1],i)&&other.open(argv[1],i)&&!stream.file,"shared streams open without a file");
        char path[2048];std::snprintf(path,sizeof(path),"%s/%s",argv[2],entry.path);auto* file=std::fopen(path,"rb");check(file,"open canonical file");
        uint32_t done=0;
        while(done<entry.size){const auto size=entry.size-done<sizeof(a)?entry.size-done:sizeof(a);
            check(stream.read(a,sizeof(a))==size&&std::fread(b,1,size,file)==size&&!std::memcmp(a,b,size),"shared member bytes match canonical");done+=uint32_t(size);}
        check(stream.read(a,1)==0,"shared EOF stops at member boundary");
        if(entry.size){check(other.read(a,1)==1,"shared second stream position independent");check(stream.seek(-1,SEEK_END)==entry.size-1&&stream.read(a,2)==1,"shared last byte isolated");}
        check(!std::fclose(file)&&!stream.close()&&!other.close(),"shared streams close");
    }
    packed_assets::shared_read=nullptr;check(!::close(shared_fd),"close shared package");
    // Every native bank of data.sm64ds reads completely and passes its lazy CRC.
    uint64_t bank_bytes=0;
    for(uint32_t i=0;i<packed_native::index.count;++i){packed_assets::Stream stream{};check(stream.open_native(argv[1],i),"open native bank");
        std::size_t n;while((n=stream.read(a,sizeof(a)))>0)bank_bytes+=n;
        check(packed_native::status(i)==packed_native::verified&&!stream.close(),"native bank verified");}
    check(packed_native::index.count==native_bank_set::count,"compiled bank set mounted");
    std::printf("native banks %u, %llu bytes\n",packed_native::index.count,(unsigned long long)bank_bytes);
    unsigned char h[128]{};auto* file=std::fopen(argv[1],"rb");check(file&&std::fread(h,1,sizeof(h),file)==sizeof(h),"header read");
    check(!std::fseek(file,0,SEEK_END),"package size");const auto size=uint64_t(std::ftell(file));check(!std::fclose(file),"close package");
    check(packed_assets::header_valid(h,sizeof(h),size),"canonical header");
    for(unsigned i=0;i<sizeof(h);++i){h[i]^=1;check(!packed_assets::header_valid(h,sizeof(h),size),"every mutated header byte rejected");h[i]^=1;}
    check(boot_memory::statistics().live_bytes==baseline.live_bytes&&boot_memory::statistics().live_blocks==baseline.live_blocks,"temporary bootstrap allocations released");
    std::printf("{\"status\":\"passed\",\"checks\":%u,\"files_compared\":%zu,\"bytes_compared\":%llu,\"global_new_calls\":0}\n",checks,packed_assets::count,(unsigned long long)rom_install_manifest::total_bytes);
}
