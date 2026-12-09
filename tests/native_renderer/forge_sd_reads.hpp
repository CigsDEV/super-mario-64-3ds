#pragma once
// Compare whole-member read paths using the actual mounted owner pack.
#include <array>
#include <cinttypes>
#include <memory>

namespace sd_reads {
inline bool requested() {
    auto* f = std::fopen(FT_OUTPUT "/stage.txt", "rb");
    if (!f) return false;
    char command[16]{};
    const bool matches = std::fscanf(f, "%15s", command) == 1 && !std::strcmp(command, "READS");
    std::fclose(f);
    return matches;
}
inline packed_assets::SharedRead actual;
inline unsigned calls, bytes;

inline std::size_t counted(std::uint64_t offset, void* output, std::size_t amount) {
    const auto got = actual(offset,output,amount);
    ++calls;
    bytes += unsigned(got);
    return got;
}

struct Sample { unsigned id, pass, order, method, size, requests, transferred; std::uint64_t ticks; };
inline bool sample(const char* member, unsigned method, unsigned char* data, std::size_t size, Sample& row) {
    char path[256];
    const int length = std::snprintf(path,sizeof(path),"s64:/%s",member);
    if (length < 0 || std::size_t(length) >= sizeof(path)) return false;
    calls = bytes = 0;
    const auto start = svcGetSystemTick();
    FILE* f = std::fopen(path,"rb");
    if (!f) return false;
    bool ok = true;
    if (method == 2) {
        const int fd = fileno(f);
        struct stat st{};
        ok = fd >= 0 && !fstat(fd,&st) && st.st_size == off_t(size);
        std::size_t pos = 0;
        while (ok && pos < size) {
            const auto got = ::read(fd,data+pos,size-pos);
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) ok = false;
            else pos += std::size_t(got);
        }
    } else {
        if (method == 1) ok = std::setvbuf(f,nullptr,_IONBF,0) == 0;
        ok = ok && !std::fseek(f,0,SEEK_END) && std::ftell(f) == long(size) &&
             !std::fseek(f,0,SEEK_SET) && std::fread(data,1,size,f) == size;
    }
    if (std::fclose(f)) ok = false;
    row.ticks = svcGetSystemTick() - start;
    row.requests = calls;
    row.transferred = bytes;
    return ok;
}

inline bool run() {
    constexpr const char* members[]={
        "extracted/dsd/files/ARCHIVE/arc0.narc","extracted/dsd/files/ARCHIVE/ar1.narc",
        "extracted/dsd/files/data/2D_cad/d_2d_op_obj_cl_ncg.bin","extracted/dsd/files/data/player/b_mario_start.bca"};
    constexpr unsigned order[][3]={{0,1,2},{1,2,0},{2,0,1},{2,1,0},{0,2,1},{1,0,2}};
    std::array<Sample,72> rows{};
    unsigned used = 0;
    if (!packed_assets::shared_handle || packed_assets::live_streams.load() ||
        packed_assets::shared_read != packed_assets::read_shared) return false;
    actual = packed_assets::shared_read;
    packed_assets::shared_read = counted;
    struct Restore { ~Restore() { packed_assets::shared_read = actual; } } restore;
    for (unsigned id = 0; id < 4; ++id) {
        const int index = packed_assets::lookup(members[id]);
        if (index < 0) return false;
        const auto& entry = rom_install_manifest::files[index];
        auto data = std::unique_ptr<unsigned char[]>(new(std::nothrow) unsigned char[entry.size]);
        if (!data) return false;
        for (unsigned pass = 0; pass < 6; ++pass) for (unsigned slot = 0; slot < 3; ++slot) {
            const auto method = order[pass][slot];
            auto& row = rows[used++];
            row = {id,pass,slot,method,entry.size,0,0,0};
            if (!sample(members[id],method,data.get(),entry.size,row) ||
                ~rom_bootstrap::detail::crc_update(UINT32_MAX,data.get(),entry.size) != entry.crc32)
                return false;
        }
    }
    auto* f = std::fopen(FT_OUTPUT "/reads.csv","wb");
    if (!f) return false;
    bool ok = std::fputs("member,pass,order,method,size,sd_reads,sd_bytes,ticks\n",f)>=0;
    for (const auto& r:rows)
        if (std::fprintf(f,"%s,%u,%u,%u,%u,%u,%u,%" PRIu64 "\n",members[r.id],r.pass,r.order,
                         r.method,r.size,r.requests,r.transferred,r.ticks)<0) ok=false;
    return std::fclose(f)==0 && ok;
}
}
