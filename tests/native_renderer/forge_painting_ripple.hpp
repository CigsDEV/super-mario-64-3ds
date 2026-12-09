// Private Old 3DS route. Approach the gate with the Circle Pad until its own
// collision code starts the ripple, then take the same pair of LCD captures.
namespace ripple {
struct Frame {
    std::uint64_t frame;
    unsigned timer, triangles, differences;
};
Frame submitted[128]{};
unsigned latest_timer, step, started_wave;
bool wave_captured, flat_captured;
std::uint64_t since;

void update(const tour::Observation& o) {
    inject=true; pad={};
    if (o.level!=2 || o.area!=1 || !o.player) {stop("left the painting room");return;}
    if (++step==1) {
        if (!gallery::place(sites[0],o)) {stop("painting approach has no floor");return;}
        since=svcGetSystemTick();
    }
    if (step>=4 && step<=8) pad.held=tour::kL;
    if (step==70) {
        visual_since=since;
        if (!record_visual(2,"cuadro-reposo",o,0) || !flat_captured) {stop("resting gate absent from render");return;}
        since=svcGetSystemTick();
    }
    if (step>70 && step<=200) {
        pad.sy=150;
        if (latest_timer || started_wave) {
            pad={};
            if (!started_wave) started_wave=step;
            if (step-started_wave==3) {
                visual_since=since;
                const bool captured=record_visual(2,"cuadro-onda",o,0);
                stop(captured && wave_captured ? nullptr : "no completed wave frame at capture");
                return;
            }
        }
    }
    if (step>200) stop("no rendered ripple during approach");
}
}
extern "C" void sm64ds_forge_ripple_submit(std::uint64_t frame,unsigned timer,unsigned triangles,unsigned differences) {
    ripple::submitted[frame%128]={frame,timer,triangles,differences};
    ripple::latest_timer=timer;
}
extern "C" bool sm64ds_forge_ripple_read(const char* action,std::uint64_t frame) {
    const auto& r=ripple::submitted[frame%128];
    if(!frame || r.frame!=frame)return false;
    auto* f=std::fopen(FT_OUTPUT "/ripple.csv","ab");
    if(!f)return false;
    const bool ok=std::fprintf(f,"%s,%" PRIu64 ",%u,%u,%u\n",action,frame,r.timer,r.triangles,r.differences)>0;
    if(std::fclose(f) || !ok)return false;
    if(!std::strcmp(action,"cuadro-onda"))ripple::wave_captured=r.timer>0 && r.triangles>2;
    else ripple::flat_captured=r.timer==0 && r.triangles==2;
    return true;
}
