#pragma once
// Native section of data.sm64ds (SM64DSP3, layout in tools/sm64ds_packer/core.py):
// the renderer banks native/NNNNN.nmd|nim after the companion payload.
// Mounting reads only the 128-byte section header and the 80-byte records
// (~43 KB), never the ~44 MB of banks. The index must reproduce the bank-set
// id compiled into this executable. Each bank's CRC-32 is checked by the first
// stream that reads it completely (the renderer reads whole banks once), or by
// an explicit pass when a reader seeks before finishing; a mismatch fails that
// read with EIO and every later open of the bank.
#include "rom_bootstrap.hpp"
#include "dsp_bootstrap.hpp"
#include "native_bank_set.hpp"
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace packed_native {
inline constexpr uint32_t alignment=512,header_bytes=128,record_bytes=80,path_bytes=32,max_count=4096;
inline constexpr uint32_t max_bank_bytes=64u*1024u*1024u;
inline constexpr uint64_t align(uint64_t value){return (value+alignment-1)/alignment*alignment;}
inline uint32_t le32(const unsigned char* p){return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
inline uint64_t le64(const unsigned char* p){return le32(p)|(uint64_t(le32(p+4))<<32);}

enum class Check { ok, other_build, invalid };

// Strict layout: names "native/" + 5 digits + ".nmd"/".nim", NUL padded, sorted;
// banks back to back at 512-byte aligned offsets; the section ends at the last bank.
inline bool valid_name(const unsigned char* p){
    static constexpr char prefix[]="native/";
    if(std::memcmp(p,prefix,7))return false;
    for(unsigned i=7;i<12;++i)if(p[i]<'0'||p[i]>'9')return false;
    if(std::memcmp(p+12,".nmd",4)&&std::memcmp(p+12,".nim",4))return false;
    for(unsigned i=16;i<path_bytes;++i)if(p[i])return false;
    return true;
}
// header: the 128-byte section header; table: count records. section_offset/
// section_bytes come from the package header. expected_*: compiled identity.
inline Check validate(const unsigned char* header,const unsigned char* table,uint32_t count,
                      uint64_t section_offset,uint64_t section_bytes,
                      const unsigned char* expected_set,uint32_t expected_count){
    if(std::memcmp(header,"SM64NAT1",8)||le32(header+8)!=count||le32(header+12)!=record_bytes||
       le32(header+16)!=alignment||!count||count>max_count)return Check::invalid;
    for(unsigned i=20;i<32;++i)if(header[i])return Check::invalid;
    for(unsigned i=96;i<header_bytes;++i)if(header[i])return Check::invalid;
    if(count!=expected_count||std::memcmp(header+32,expected_set,32))return Check::other_build;
    const auto table_digest=dsp_bootstrap::sha256(table,std::size_t(count)*record_bytes);
    if(std::memcmp(table_digest.data(),header+64,32))return Check::invalid;
    const uint64_t end=section_offset+section_bytes;
    if(end<section_offset||end>uint64_t(INT32_MAX))return Check::invalid;
    uint64_t at=align(section_offset+header_bytes+uint64_t(count)*record_bytes);
    dsp_bootstrap::Sha256 set;
    for(uint32_t i=0;i<count;++i){
        const unsigned char* r=table+std::size_t(i)*record_bytes;
        const uint32_t size=le32(r+40);
        if(!valid_name(r)||(i&&std::memcmp(r-record_bytes,r,path_bytes)>=0)||le64(r+32)!=at||
           !size||size>max_bank_bytes||at+size>end)return Check::invalid;
        set.update(r+7,9);static constexpr uint8_t nul=0;set.update(&nul,1);set.update(r+48,32);
        at=align(at+size);
    }
    const unsigned char* last=table+std::size_t(count-1)*record_bytes;
    if(le64(last+32)+le32(last+40)!=end)return Check::invalid;
    const auto digest=set.finish();
    return std::memcmp(digest.data(),expected_set,32)?Check::invalid:Check::ok;
}

// The mounted index. Installed once; a later verification of the same build
// produces the identical table (the layout is fully determined by the set).
struct Index { unsigned char* records=nullptr; unsigned char* state=nullptr; uint32_t count=0; };
inline Index index;
enum : unsigned char { unchecked=0, verified=1, damaged=2 };
inline bool install(unsigned char* table,uint32_t count){
    if(index.records){
        const bool same=index.count==count&&!std::memcmp(index.records,table,std::size_t(count)*record_bytes);
        std::free(table);return same;
    }
    auto* state=static_cast<unsigned char*>(std::calloc(count,1));
    if(!state){std::free(table);return false;}
    index.records=table;index.state=state;index.count=count;return true;
}
inline const unsigned char* record(uint32_t i){return index.records+std::size_t(i)*record_bytes;}
inline const char* path(uint32_t i){return reinterpret_cast<const char*>(record(i));}
inline uint32_t offset(uint32_t i){return uint32_t(le64(record(i)+32));}
inline uint32_t size(uint32_t i){return le32(record(i)+40);}
inline uint32_t crc32(uint32_t i){return le32(record(i)+44);}
inline unsigned char status(uint32_t i){return __atomic_load_n(index.state+i,__ATOMIC_ACQUIRE);}
inline void mark(uint32_t i,bool ok){
    __atomic_store_n(index.state+i,ok?verified:damaged,__ATOMIC_RELEASE);
    if(!ok)std::fprintf(stderr,"Damaged native bank %s in data.sm64ds; re-extract it with the current converter\n",path(i));
}
inline int lookup(const char* name){
    if(!name||!index.records||std::strlen(name)>=path_bytes)return -1;
    uint32_t lo=0,hi=index.count;
    while(lo<hi){const uint32_t mid=lo+(hi-lo)/2;const int cmp=std::strncmp(name,path(mid),path_bytes);
        if(!cmp)return int(mid);
        if(cmp<0)hi=mid;else lo=mid+1;}
    return -1;
}
// "native" is the only directory of the section.
inline bool directory(const char* name){return index.records&&name&&!std::strcmp(name,"native");}
} // namespace packed_native
