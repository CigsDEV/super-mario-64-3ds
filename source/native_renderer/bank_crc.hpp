#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace sm64ds::render::detail {
constexpr std::array<std::uint32_t,256> crc_table() noexcept {
    std::array<std::uint32_t,256> table{};
    for(unsigned i=0;i<256;++i){
        std::uint32_t v=i;
        for(unsigned bit=0;bit<8;++bit)v=(v>>1)^((v&1)?0xedb88320u:0u);
        table[i]=v;
    }
    return table;
}
inline constexpr auto bank_crc_table=crc_table();
// Advance four input bytes together, using the same reflected polynomial as
// the package verifier. Model and image banks are verified at first sight.
inline constexpr auto bank_crc_slices=[] {
    std::array<std::array<std::uint32_t,256>,4> table{};
    table[0]=bank_crc_table;
    for(unsigned slice=1;slice<4;++slice){
        for(unsigned i=0;i<256;++i){
            const auto prior=table[slice-1][i];
            table[slice][i]=(prior>>8)^table[0][prior&255];
        }
    }
    return table;
}();
inline std::uint32_t bank_crc_update(std::uint32_t crc,const std::uint8_t* p,std::size_t n) noexcept {
    while(n>=4){
        crc^=std::uint32_t(p[0])|(std::uint32_t(p[1])<<8)|
             (std::uint32_t(p[2])<<16)|(std::uint32_t(p[3])<<24);
        crc=bank_crc_slices[3][crc&255]^bank_crc_slices[2][(crc>>8)&255]^
            bank_crc_slices[1][(crc>>16)&255]^bank_crc_slices[0][crc>>24];
        p+=4;n-=4;
    }
    for(std::size_t i=0;i<n;++i)crc=bank_crc_table[(crc^p[i])&255]^(crc>>8);
    return crc;
}
// Caller supplies a valid byte span. Exclusion can extend beyond a short
// span; this also permits checksumming truncated inputs in diagnostics/tests.
inline std::uint32_t bank_crc32(const std::uint8_t* data,std::size_t bytes,std::size_t zero_at) noexcept {
    if(zero_at>=bytes)return ~bank_crc_update(0xffffffffu,data,bytes);
    auto crc=bank_crc_update(0xffffffffu,data,zero_at);
    constexpr std::uint8_t zero[4]{};
    const auto remaining=bytes-zero_at;
    const auto skipped=remaining<4?remaining:4;
    crc=bank_crc_update(crc,zero,skipped);
    return ~bank_crc_update(crc,data+zero_at+skipped,remaining-skipped);
}
}
