// A game may still have NitroFS streams open during its shutdown. The next
// process can remove the fixture pack after the OS has released every handle.
#pragma once
namespace forge_sd_result {
constexpr char pending[] = FT_OUTPUT "/sd-cleanup.pending";
constexpr char temporary[] = FT_OUTPUT "/sd-cleanup.tmp";
struct Record {
    char run[33]{};
    char detail[192]{};
    unsigned live=0;
    unsigned char mounted=0, passed=0;
};
inline bool finishing_game=false;
inline bool active_id(char (&run)[33]) {
    FILE* f=std::fopen(FT_ACTIVE,"rb");
    if(!f)return false;
    const bool ok=std::fscanf(f,"%32[0-9a-f]",run)==1 && std::strlen(run)==32;
    return std::fclose(f)==0 && ok;
}
inline bool persist(const Record& record) {
    FILE* f=std::fopen(temporary,"wb");
    if(!f)return false;
    const bool ok=std::fwrite(&record,sizeof(record),1,f)==1 && std::fflush(f)==0 && ::fsync(::fileno(f))==0;
    return std::fclose(f)==0 && ok && std::rename(temporary,pending)==0;
}
}
extern "C" int __real_ft_finish(int,const char*);
extern "C" int __wrap_ft_finish(int passed,const char* detail) {
    using namespace forge_sd_result;
    if(!finishing_game)return __real_ft_finish(passed,detail);
    Record r{};
    r.live=packed_assets::live_streams.load();r.mounted=packed_assets::mounted;r.passed=passed!=0;
    std::snprintf(r.detail,sizeof r.detail,"%s",detail?detail:"");
    if(!active_id(r.run)||!persist(r))return __real_ft_finish(0,"SD cleanup handoff write failed");
    aptSetChainloaderToSelf();
    return 1;
}
namespace forge_sd_result {
// -1 starts the gameplay process. A completed handoff always returns to Forge.
inline int resume() {
    FILE* f=std::fopen(pending,"rb");
    if(!f)return errno==ENOENT ? -1 : (__real_ft_finish(0,"SD cleanup handoff open failed"),1);
    Record r{};
    const bool read=std::fread(&r,sizeof(r),1,f)==1 && std::fgetc(f)==EOF && !std::ferror(f);
    const bool closed=std::fclose(f)==0;
    char id[33]{};
    if(!read||!closed||r.mounted>1||r.passed>1||!active_id(id)||std::memcmp(id,r.run,sizeof id)!=0){
        __real_ft_finish(0,"SD cleanup handoff invalid for this run");return 1;
    }
    r.detail[sizeof(r.detail)-1]=0;
    const bool cleaned=forge_sd::cleanup();
    f=std::fopen(FT_OUTPUT "/storage.txt","wb");
    bool noted=false;
    if(f){
        noted=std::fprintf(f,"run=%s mounted_at_game_exit=%u streams_at_game_exit=%u fresh_process_cleanup=%u\n",
                           id,unsigned(r.mounted),r.live,unsigned(cleaned))>0;
        noted=std::fclose(f)==0 && noted;
    }
    if(!cleaned||!noted||std::remove(pending)!=0){
        __real_ft_finish(0,"SD pack cleanup or storage receipt failed after restart");return 1;
    }
    return __real_ft_finish(r.passed,r.detail)?0:1;
}
}
