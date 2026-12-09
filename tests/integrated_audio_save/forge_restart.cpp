#include "port.h"
#include "atomic_file.hpp"
#include <cstdio>
#include <cstring>
#ifdef __3DS__
#include <3ds.h>
#endif

const char* exercise_slots(bool fresh_load);

static int finish(bool ok, const char* detail) {
#ifdef __3DS__
    return ft_finish(ok,detail) ? 0 : 1;
#else
    std::puts(detail);
    return ok ? 0 : 1;
#endif
}

int main() {
    unsigned pid;
#ifdef __3DS__
    if (!ft_begin()) return 1;
    bool is_new = true;
    if (R_FAILED(APT_CheckNew3DS(&is_new)) || is_new) return finish(false,"Old 3DS required");
    u32 kernel_pid;
    if (R_FAILED(svcGetProcessId(&kernel_pid,CUR_PROCESS_HANDLE))) return finish(false,"process ID");
    pid = kernel_pid;
#else
    pid = getpid();
#endif
    // The receiver requires /out to be empty before starting each job and
    // collects it only after returning to the receiver. Both launches share it.
    constexpr char marker[] = FT_OUTPUT "/writer-pid.txt";
    FILE* f = std::fopen(marker,"rb");
    if (!f && errno != ENOENT) return finish(false,"read restart marker");
    if (f) {
        unsigned writer = 0;
        char suffix;
        bool valid = std::fscanf(f,"%u%c",&writer,&suffix)==2 && suffix=='\n' &&
                     std::fgetc(f)==EOF && !std::ferror(f);
        if (std::fclose(f) || !valid || !writer || writer==pid)
            return finish(false,"invalid or same-process restart");
        if (const char* error = exercise_slots(true)) return finish(false,error);
        char detail[128];
        std::snprintf(detail,sizeof detail,"three fresh slots verified; writer PID %u, reader PID %u",writer,pid);
        return finish(true,detail);
    }
    if (const char* error = exercise_slots(false)) return finish(false,error);
    char text[32];
    int size = std::snprintf(text,sizeof text,"%u\n",pid);
    if (!integrated_storage::replace_file(marker,text,size)) return finish(false,"persist writer PID");
#ifdef __3DS__
    // ft_begin normally returns to the receiver. Only the verified writer
    // overrides it. Process two calls ft_begin again and publishes the verdict.
    aptSetChainloaderToSelf();
#endif
    return 0;
}
