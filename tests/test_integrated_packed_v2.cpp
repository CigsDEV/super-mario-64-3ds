// Game-side reader of SM64DSP3 packages written by tools/sm64ds_packer/core.py,
// and the level preload (packed_preload.hpp) behind the RAM-backed device.
// Driven by tests/test_packed_v2.py with synthetic packages; compiled against
// the synthetic manifest and bank set in tests/integrated_packed_v2/.
#include "packed_assets.hpp"
#include <algorithm>
#include <cstdlib>
#include <fcntl.h>
#include <new>
#include <string>
#include <unistd.h>
static unsigned checks=0;
static bool forbid_new=false;
void* operator new(std::size_t n){if(forbid_new)std::abort();if(void* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{std::free(p);}void operator delete[](void* p)noexcept{std::free(p);}
void operator delete(void* p,std::size_t)noexcept{std::free(p);}void operator delete[](void* p,std::size_t)noexcept{std::free(p);}
static void check(bool ok,const char* message){++checks;if(!ok){std::fprintf(stderr,"FAIL %u %s\n",checks,message);std::exit(1);}}
static std::string slurp(const std::string& path){
    std::string out;auto* f=std::fopen(path.c_str(),"rb");check(f,"open expected bank");
    char b[4096];std::size_t n;while((n=std::fread(b,1,sizeof b,f))>0)out.append(b,n);std::fclose(f);return out;
}
static std::string read_all(packed_assets::Stream& stream,std::size_t chunk){
    std::string out;char b[1000];std::size_t n;
    while((n=stream.read(b,chunk<sizeof b?chunk:sizeof b))>0)out.append(b,n);return out;
}
static void read_banks(const char* package,const char* banks,bool shared){
    for(uint32_t i=0;i<packed_native::index.count;++i){
        const char* path=packed_native::path(i);
        check(packed_native::lookup(path)==int(i),"every bank found by its path");
        const auto expected=slurp(std::string(banks)+"/"+(path+7));
        packed_assets::Stream stream{};check(stream.open_native(package,i),"open bank");
        check(shared==!stream.file,"shared reader needs no file");
        check(stream.seek(0,SEEK_END)==int64_t(expected.size())&&stream.seek(0,SEEK_SET)==0,"bank size by SEEK_END");
        check(read_all(stream,999)==expected,"bank bytes match the written bank");
        check(packed_native::status(i)==packed_native::verified,"complete sequential read verifies the bank");
        check(stream.close()==0,"close bank");
        // Out-of-order access to a verified bank serves bytes directly.
        packed_assets::Stream again{};check(again.open_native(package,i),"reopen bank");
        char last=0;check(again.seek(-1,SEEK_END)==int64_t(expected.size()-1)&&again.read(&last,1)==1&&last==expected.back(),"seek then read");
        check(again.close()==0,"close reopened bank");
    }
}
// ---- level preload ----------------------------------------------------------
namespace pp=packed_preload;
static std::size_t allowed=std::size_t(1)<<30;
static unsigned char store[sizeof(pp::StoreFile)];static bool stored=false;
static int damaged_fd=-1;
static std::string read_member(const char* package,unsigned i,int64_t at=0,std::size_t n=~std::size_t(0)){
    packed_assets::Stream stream{};check(stream.open(package,i),"open member");
    check(stream.seek(at,SEEK_SET)==at,"seek member");
    std::string out;char b[1000];std::size_t got;
    while(out.size()<n&&(got=stream.read(b,std::min(sizeof b,n-out.size())))>0)out.append(b,got);
    check(stream.close()==0,"close member");return out;
}
static std::string expected_member(const char* package,unsigned i,int64_t at=0,std::size_t n=~std::size_t(0)){
    auto* f=std::fopen(package,"rb");check(f!=nullptr,"open package");
    const auto& e=rom_install_manifest::files[i];if(n>std::size_t(e.size-at))n=std::size_t(e.size-at);
    std::string out(n,'\0');check(!std::fseek(f,long(packed_assets::offsets[i]+at),SEEK_SET)&&std::fread(out.data(),1,n,f)==n,"read expected");
    std::fclose(f);return out;
}
static bool in_ram(unsigned member,uint32_t at=0,uint32_t n=0){
    return pp::resident(packed_assets::offsets[member]+at,n?n:rom_install_manifest::files[member].size);}
static void read_bank(const char* package,unsigned bank){
    packed_assets::Stream stream{};check(stream.open_native(package,bank),"open bank");
    check(read_all(stream,1000).size()==packed_native::size(bank)&&stream.close()==0,"read bank");
}
static void reset_learned(){
    std::memset(pp::learned,0,sizeof pp::learned);std::memset(pp::learned_count,0,sizeof pp::learned_count);
    pp::learned_loaded=false;pp::learned_dirty=false;
}
static int preload(const char* package,const char* damaged){
    check(pp::section.sound_files==3&&pp::section.sets==3&&pp::section.sound_member==2,"preload section mounted");
    check(pp::section.bank_of(0)==2&&pp::section.bank_of(3)==0&&pp::section.bank_of(1)==-1,"bank map");
    check(pp::sound_at(0)==0&&pp::sound_at(999)==0&&pp::sound_at(1000)==1&&pp::sound_at(4000)==-1,"sound files");
    auto& host=pp::host;
    host.allocate=[](std::size_t n)->void*{
        if(pp::resident_bytes[pp::group_common]+pp::resident_bytes[pp::group_level]+n>allowed)return nullptr;return std::malloc(n);};
    host.release=[](void* p){std::free(p);};
    host.store_read=[](void* out,std::size_t n){if(!stored||n!=sizeof store)return false;std::memcpy(out,store,n);return true;};
    host.store_write=[](const void* data,std::size_t n){if(n!=sizeof store)return false;std::memcpy(store,data,n);stored=true;return true;};
    const unsigned c_bin=2,d_bin=3,a_tsv=0,b_bin=1;
    // Level 5: common (sound file 0 + bank 1) once, then the manifest (bank 0
    // + sound file 1): members, banks and sound files all RAM-resident.
    const auto bank_in_ram=[](unsigned bank){return pp::resident(uint32_t(packed_native::offset(bank)),packed_native::size(bank));};
    pp::enter(5);
    check(pp::phase==pp::load&&pp::level==5,"load phase");
    check(!in_ram(d_bin)&&in_ram(c_bin,0,1000)&&in_ram(c_bin,1000,3000)&&!in_ram(a_tsv),"manifest and common in RAM");
    check(bank_in_ram(0)&&bank_in_ram(1)&&!bank_in_ram(2),"set banks are RAM-resident");
    // BUILD165: a sound file keeps the tail of its 32-byte slot (the DS loader
    // reads whole 32-byte blocks), never the next file's bytes.
    check(in_ram(c_bin,1000,3008)&&!in_ram(c_bin,1000,3009)&&in_ram(c_bin,0,1000)&&!in_ram(c_bin,0,1001),"sound slot tails");
    // The level load reads a.tsv (SD), b.bin (boot cache) and c.bin (RAM).
    auto before=pp::io.sd_reads.load();
    check(read_member(package,a_tsv)==expected_member(package,a_tsv),"a.tsv bytes");
    check(pp::io.sd_reads.load()>before,"a.tsv from the SD while loading");
    check(read_member(package,b_bin)==expected_member(package,b_bin),"b.bin bytes");
    before=pp::io.sd_reads.load();auto ram=pp::io.ram_reads.load();
    check(read_member(package,c_bin,0,4000)==expected_member(package,c_bin,0,4000),"sound files from RAM");
    check(pp::io.sd_reads.load()==before&&pp::io.ram_reads.load()>=ram+4,"sound reads served by RAM");
    // BUILD165: a read crossing from one resident sound file into the next.
    before=pp::io.sd_reads.load();
    check(read_member(package,c_bin,900,200)==expected_member(package,c_bin,900,200)&&pp::io.sd_reads.load()==before,
          "read across two sound files from RAM");
    // End of the load window: followed a.tsv (<= 32 KiB) and its bank join
    // the RAM set; warm list in order.
    uint16_t banks[16];uint32_t bytes=0;
    const uint32_t n=pp::ready(banks,16,1u<<30,bytes);
    check(n==3&&banks[0]==2&&banks[1]==0&&banks[2]==1,"warm list: followed, manifest, common");
    check(bytes==packed_native::size(0)+packed_native::size(1)+packed_native::size(2),"warm bytes");
    check(in_ram(a_tsv)&&bank_in_ram(2)&&!in_ram(d_bin),"followed member and bank kept");
    for(uint32_t i=0;i<n;++i)read_bank(package,banks[i]);
    pp::begin_play();
    check(pp::phase==pp::play,"play phase");
    // Play: preloaded reads never reach the SD, banks re-read after an
    // eviction included.
    const auto play_reads=pp::io.play_sd_reads.load();auto misses=pp::io.misses.load();
    check(read_member(package,a_tsv)==expected_member(package,a_tsv)&&
          read_member(package,c_bin,0,4000)==expected_member(package,c_bin,0,4000),"play reads");
    for(uint32_t i=0;i<n;++i)read_bank(package,banks[i]);
    check(pp::io.play_sd_reads.load()==play_reads&&pp::io.misses.load()==misses,"no SD read in play");
    // A miss: logged once, learned with its bank.
    check(read_member(package,d_bin)==expected_member(package,d_bin),"d.bin from the SD");
    check(read_member(package,d_bin)==expected_member(package,d_bin),"d.bin again");
    check(pp::io.misses.load()==misses+1&&pp::io.play_sd_reads.load()>play_reads,"one preload_miss");
    check(pp::learned_count[5]==2&&pp::learned[5][0]==pp::make_ref(pp::kind_member,d_bin)&&
          pp::learned[5][1]==pp::make_ref(pp::kind_bank,0),"miss learned with its bank");
    // The sound archive outside its files: reported, never learned whole.
    check(read_member(package,c_bin,4000)==expected_member(package,c_bin,4000),"archive tail");
    check(pp::io.misses.load()==misses+2&&pp::learned_count[5]==2,"archive tail not learned");
    pp::leave();
    check(pp::phase==pp::menu&&stored,"learned lists saved at the transition");
    // Level 6: the level set is released, common stays; a capped warm list;
    // an unwarmed bank opened in play is learned.
    pp::enter(6);
    check(!in_ram(a_tsv)&&in_ram(c_bin,0,1000)&&!in_ram(c_bin,1000,3000)&&!bank_in_ram(2)&&bank_in_ram(1),
          "level set released, common kept");
    check(pp::ready(banks,16,500,bytes)==0&&bytes==0,"warm list capped by bytes");
    pp::begin_play();
    read_bank(package,2);
    check(pp::learned_count[6]==1&&pp::learned[6][0]==pp::make_ref(pp::kind_bank,2),"unwarmed bank learned");
    pp::leave();
    // Level 5 again: the learned d.bin is preloaded and kept for play.
    pp::enter(5);
    check(in_ram(d_bin),"learned member preloaded");
    check(pp::ready(banks,16,1u<<30,bytes)==2&&banks[0]==0&&in_ram(d_bin),"learned member kept for play");
    pp::begin_play();
    const auto misses2=pp::io.misses.load();
    check(read_member(package,d_bin)==expected_member(package,d_bin)&&pp::io.misses.load()==misses2,"no miss after learning");
    pp::leave();
    // Persistence: a restart reloads the lists; another bank set ignores them.
    reset_learned();pp::load_learned();
    check(pp::learned_count[5]==2&&pp::learned_count[6]==1,"learned lists restored");
    static const unsigned char other[32]{1};
    const auto* identity=host.identity;host.identity=other;reset_learned();pp::load_learned();
    check(pp::learned_count[5]==0&&pp::learned_count[6]==0,"another bank set: lists ignored");
    host.identity=identity;reset_learned();pp::load_learned();
    // Budget: d.bin does not fit, it stays on the SD and still reads correctly.
    // BUILD165: sound file 1 (3000 bytes) is held with its 32-byte slot tail.
    pp::enter(6);allowed=pp::resident_bytes[pp::group_common]+3008;
    pp::enter(5);
    check(!in_ram(d_bin)&&in_ram(c_bin,1000,3000)&&!bank_in_ram(0),"over budget: skipped");
    check(read_member(package,d_bin)==expected_member(package,d_bin),"skipped member still reads");
    // A warmed bank that did not fit in RAM and is read again in play (the
    // renderer evicted it): an SD read, reported, not learned.
    check(pp::ready(banks,16,1u<<30,bytes)==2&&banks[0]==0,"warm list without RAM copy");
    pp::begin_play();misses=pp::io.misses.load();
    read_bank(package,0);
    check(pp::io.misses.load()==misses+1&&pp::learned_count[5]==2,"evicted bank reported, not learned");
    pp::leave();
    // Damage after mount: CRC check during preload refuses the unit.
    allowed=std::size_t(1)<<30;pp::enter(6);
    damaged_fd=::open(damaged,O_RDONLY);check(damaged_fd>=0,"open damaged copy");
    const auto read=host.read;
    host.read=[](uint64_t offset,void* out,std::size_t n)->std::size_t{
        const auto got=::pread(damaged_fd,out,n,off_t(offset));return got<0?0:std::size_t(got);};
    pp::enter(5);
    check(!in_ram(d_bin)&&in_ram(c_bin,1000,3000),"damaged unit refused");
    host.read=read;::close(damaged_fd);
    std::printf("{\"status\":\"passed\",\"checks\":%u}\n",checks);return 0;
}
int main(int argc,char** argv){
    check(argc>=3,"usage MODE PACKAGE [ARG]");
    const std::string mode=argv[1];const char* package=argv[2];const char* arg=argc>3?argv[3]:"";
    // Verification itself makes no global allocation (it runs before the game heap).
    forbid_new=true;const auto result=packed_assets::verify(package);forbid_new=false;
    if(mode=="reject"){
        if(result.ok||result.error.find(arg)==std::string::npos){
            std::fprintf(stderr,"expected rejection containing '%s', got ok=%u '%s'\n",arg,unsigned(result.ok),result.error.c_str());return 1;}
        std::printf("{\"status\":\"passed\",\"rejected\":\"%s\"}\n",result.error.c_str());return 0;
    }
    check(result.ok,result.error.c_str());check(result.root=="s64:","mounted asset root");
    check(packed_native::index.count==native_bank_set::count,"index installed at mount");
    for(uint32_t i=0;i<packed_native::index.count;++i)check(packed_native::status(i)==packed_native::unchecked,"banks unchecked after mount");
    if(mode=="preload")return preload(package,arg);
    if(mode=="damaged"||mode=="damaged-seek"){
        const int bank=packed_native::lookup(arg);check(bank>=0,"damaged bank listed");
        packed_assets::Stream stream{};check(stream.open_native(package,unsigned(bank)),"open damaged bank before it is known");
        char b[1000];errno=0;
        if(mode=="damaged-seek"){check(stream.seek(100,SEEK_SET)==100&&stream.read(b,10)==0&&errno==EIO,"seek forces the check first");}
        else{std::size_t n,total=0;while((n=stream.read(b,sizeof b))>0)total+=n;
            check(errno==EIO&&stream.position<int64_t(stream.size)&&total+sizeof b>=stream.size,"final read of a damaged bank fails");}
        check(packed_native::status(unsigned(bank))==packed_native::damaged&&stream.close()==0,"bank marked damaged");
        packed_assets::Stream again{};errno=0;check(!again.open_native(package,unsigned(bank))&&errno==EIO,"damaged bank refused afterwards");
        for(uint32_t i=0;i<packed_native::index.count;++i)if(int(i)!=bank){packed_assets::Stream other{};
            check(other.open_native(package,i)&&read_all(other,1000).size()==other.size&&other.close()==0&&
                  packed_native::status(i)==packed_native::verified,"other banks still verify");}
        std::printf("{\"status\":\"passed\",\"checks\":%u}\n",checks);return 0;
    }
    check(mode=="accept"&&argc==4,"accept PACKAGE BANK_DIRECTORY");
    for(const char* path:{"native/0000.nmd","native/00003.nmd","native/00001.nim","native/00001.nmd/","../native/00001.nmd","native",""})
        check(packed_native::lookup(path)==-1,"unknown or malformed bank path refused");
    check(packed_native::directory("native")&&!packed_native::directory("native/"),"native directory");
    check(packed_assets::lookup("native/00001.nmd")==-1,"banks are not companion members");
    // Companion members still read from the same package.
    for(unsigned i=0;i<packed_assets::count;++i){const auto& e=rom_install_manifest::files[i];
        check(packed_assets::lookup(e.path)==int(i),"member lookup");
        packed_assets::Stream stream{};check(stream.open(package,i),"open member");
        const auto bytes=read_all(stream,700);check(bytes.size()==e.size&&
            rom_bootstrap::detail::crc(reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size())==e.crc32,"member bytes");
        check(stream.close()==0,"close member");}
    read_banks(package,arg,false);
    // A second verification of the same package keeps the mounted index.
    {const auto again=packed_assets::verify(package);check(again.ok&&packed_native::index.count==native_bank_set::count,"re-verify keeps index");}
    // Shared reader (3DS: one SD handle): banks read at absolute package offsets.
    for(uint32_t i=0;i<packed_native::index.count;++i)__atomic_store_n(packed_native::index.state+i,packed_native::unchecked,__ATOMIC_RELEASE);
    static int fd=-1;fd=::open(package,O_RDONLY);check(fd>=0,"open shared package");
    packed_assets::shared_read=[](uint64_t offset,void* output,std::size_t amount)->std::size_t{
        const auto got=::pread(fd,output,amount,off_t(offset));return got<0?0:std::size_t(got);};
    read_banks(package,arg,true);
    packed_assets::shared_read=nullptr;check(!::close(fd),"close shared package");
    // Every header byte matters.
    unsigned char h[128]{};auto* file=std::fopen(package,"rb");check(file&&std::fread(h,1,sizeof h,file)==sizeof h,"header read");
    std::fseek(file,0,SEEK_END);const auto size=uint64_t(std::ftell(file));std::fclose(file);
    check(packed_assets::header_valid(h,sizeof h,size),"written header valid");
    check(!packed_assets::header_valid(h,sizeof h,size+1)&&!packed_assets::header_valid(h,sizeof h,size-1),"file size bound");
    // A native size (@112) change inside the 512-byte alignment keeps the
    // preload offset: the native index check of verify() rejects it.
    const std::string whole=slurp(package),mutated=std::string(package)+".header";
    for(unsigned i=0;i<sizeof h;++i){
        h[i]^=1;
        if(i>=112&&i<120&&packed_assets::header_valid(h,sizeof h,size)){
            std::string copy=whole;copy[i]=char(h[i]);
            auto* f=std::fopen(mutated.c_str(),"wb");check(f&&std::fwrite(copy.data(),1,copy.size(),f)==copy.size()&&!std::fclose(f),"write mutated");
            check(!packed_assets::verify(mutated.c_str()).ok,"native size mutation rejected by verify");std::remove(mutated.c_str());
        }else check(!packed_assets::header_valid(h,sizeof h,size),"every mutated header byte rejected");
        h[i]^=1;
    }
    std::printf("{\"status\":\"passed\",\"checks\":%u,\"banks\":%u,\"members\":%zu}\n",checks,packed_native::index.count,packed_assets::count);
}
