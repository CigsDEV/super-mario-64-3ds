// Included only in the privately instrumented Reentry test driver.
bool sm64ds_forge_lcd_pair(unsigned, const char*, std::uint64_t, std::uint64_t&);
extern "C" int sm64ds_fresh_native_report_pause(int);

namespace {
bool visual = false;
std::uint64_t visual_since = 0;
unsigned visual_pairs = 0;

// Called after the driver validates the live observation. Hold the same pause
// used for manual reports through both reads, PNG encoding and the SD ledger.
bool record_visual(unsigned level, const char* action, const tour::Observation& o,
                   unsigned boot) {
    const bool paused = visual_since && sm64ds_fresh_native_report_pause(1);
    std::uint64_t frame = 0;
    const bool pair = paused && sm64ds_forge_lcd_pair(level, action, visual_since, frame);
    visual_since = 0;
    bool logged = false;
    if (auto* f = std::fopen(FT_OUTPUT "/visual.csv", "ab")) {
        logged = std::fseek(f, 0, SEEK_END) == 0;
        const long size = std::ftell(f);
        logged = logged && size >= 0 && (size || std::fputs(
            "level,action,boot,scene,observed_level,area,character,render_frame,update,complete\n", f) >= 0);
        logged = logged && std::fprintf(f,"%u,%s,%u,%u,%d,%d,%d,%llu,%u,%u\n",level,action,boot,
            o.scene,o.level,o.area,o.character,(unsigned long long)frame,o.updates,unsigned(pair)) > 0;
        logged = std::fclose(f) == 0 && logged;
    }
    if (paused) sm64ds_fresh_native_report_pause(0);
    if (pair && logged) ++visual_pairs;
    return pair && logged;
}
}
