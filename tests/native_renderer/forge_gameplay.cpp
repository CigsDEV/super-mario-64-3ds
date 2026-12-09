// Replaces test_mode.o only in the private forge.test game. The render worker
// records to RAM. The host writes the level's CSV after the game shuts down.
#include "test_mode.h"
#include "test_mode_journey.hpp"
#include "forge_phases.hpp"
#include "hang_watchdog.hpp"
#include "port.h"
#include <3ds.h>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>

namespace tour = sm64ds::test_mode;
extern "C" unsigned sm64ds_render60_scene();
extern "C" int sm64ds_title_menu_state();

namespace {
tour::Runner runner;
tour::JourneyRunner journey;
tour::Pad pad;
std::atomic<bool> quit{false};
bool journey_run=false, skip_run=false, started=false, finished=false, inject=false;
int first=0, levels=1, steps=0, current=0, prior_failures=0;
unsigned updates=0, windows=0, reports=0;
tour::Resume resume;
unsigned observed_mask=0, prior_intervals=0;
int retried_step=-1;
bool reenter=false, ran=false, transition=false;
unsigned next_step=0;
const char* transition_action="";
unsigned limit(){return steps?unsigned(steps):tour::kBaseSteps;}
const char* failure=nullptr;
struct Window {
    const char* name=nullptr;
    int level=-1,area=-1,character=-1;
    std::int32_t start_x=0,start_y=0,start_z=0,end_x=0,end_y=0,end_z=0;
    unsigned observed_updates=0,paused_updates=0,controlled_updates=0,airborne_updates=0;
    bool measure_jump=false, reported=false;
};
Window windows_info[tour::kMaxReports+2];
std::atomic<unsigned> active_window{0};
// data.sm64ds reads (packed_assets_3ds.hpp): cumulative, sampled per frame.
// play_sd_reads/misses only grow during level play; a run with level
// preload proves 0 SD accesses by keeping them flat inside every window.
struct Sm64dsPackageIo {u32 sd_reads,sd_bytes,ram_reads,ram_bytes,play_sd_reads,play_sd_bytes,misses,phase;};
extern "C" void sm64ds_package_io(Sm64dsPackageIo*) __attribute__((weak));
struct Frame {u64 frame,end; u32 window,update,render,bank,gpu_us,error,scene; u32 sd_reads,sd_bytes,play_sd_reads,misses;
    sm64ds::forge::Phases phases;};
Frame frames[4096];
unsigned written=0;
bool overflow=false;
#ifdef SM64DS_FORGE_ACTOR_PROFILE
}
// BUILD166 Forge-Profile (forge_actor_profile_3ds.cpp): per-actor-class game
// update clocks, folded per report window and written after shutdown.
extern "C" int sm64ds_forge_actor_profile_write(int level,unsigned base,int append);
extern "C" unsigned sm64ds_forge_active_window(){return active_window.load(std::memory_order_relaxed);}
namespace {
#endif

void stop(const char* why){
    active_window.store(0);
    failure=why;
    finished=true;
    quit.store(true);
}
void open_window(const tour::Observation& o){
    if(windows+1>=sizeof(windows_info)/sizeof(*windows_info)){stop("too many windows");return;}
    ++windows;
    windows_info[windows]={nullptr,o.level,o.area,o.character,o.x,o.y,o.z,o.x,o.y,o.z};
    const auto* step=journey_run?nullptr:runner.current();
    windows_info[windows].name=step?step->id:nullptr;
    windows_info[windows].measure_jump=step && !std::strcmp(step->id,"salto");
    active_window.store(windows);
}
void close_window(const char* name,const tour::Observation& o){
    if(active_window.exchange(0)!=windows || !windows || windows_info[windows].reported){stop("unexpected report");return;}
    auto& w=windows_info[windows];
    w.name=name;w.level=o.level;w.area=o.area;w.character=o.character;
    w.reported=true;
    ++reports;
}
bool read_case(){
    FILE* f=std::fopen(FT_OUTPUT "/stage.txt","rb");
    if(!f)return false;
    char mode[12]{},extra;
    const int n=std::fscanf(f,"%11s%d%d%d %c",mode,&first,&levels,&steps,&extra);
    std::fclose(f);
    // JSKIP (BUILD167): the journey, mashing START in the opening.
    skip_run=!std::strcmp(mode,"JSKIP");
    journey_run=skip_run || !std::strcmp(mode,"JOURNEY");
    if(n!=4 || (!journey_run && std::strcmp(mode,"SM64DS")) || first<0 || levels<1 ||
       first>=int(tour::kTourLevels) || levels>int(tour::kTourLevels)-first || steps<0 || steps>15 ||
       (journey_run && (first || levels!=1 || steps)))return false;
    current=first;
    f=std::fopen(FT_OUTPUT "/progress.txt","rb");
    if(!f)return errno==ENOENT;
    char line[128]{};
    const bool whole=std::fgets(line,sizeof line,f) && std::fgetc(f)==EOF && !std::ferror(f);
    std::fclose(f);
    if(!whole)return false;
    const int fields=std::sscanf(line,"%d%d%u%u%x%d%u%u %c",&current,&prior_failures,
        &resume.step,&resume.reentries,&observed_mask,&retried_step,&prior_intervals,&resume.failed,&extra);
    resume.reports=__builtin_popcount(observed_mask);
    return ((fields==2 && std::sscanf(line,"%d%d %c",&current,&prior_failures,&extra)==2) || (fields==8 && !journey_run && resume.step<limit() &&
        resume.reentries>0 && resume.reentries<=tour::kMaxReentries &&
        retried_step>=-1 && retried_step<int(limit()) && !(observed_mask>>resume.step) &&
        resume.failed<=1)) && current>=first && current<first+levels &&
        prior_failures>=0 && prior_failures<=current-first;
}
tour::Observation observe(){
    tour::Observation o;
    o.updates=updates;o.scene=sm64ds_render60_scene();
    Sm64dsTestPlayer p{};sm64ds_test_game_observe(o.scene,&p);
    o.level=p.level;o.area=p.area;o.character=p.character;o.player=p.present;
    o.x=p.x;o.y=p.y;o.z=p.z;o.angle=static_cast<std::int16_t>(p.angle);
    o.body=p.body;o.control=p.control;o.paused=p.paused;o.pause_locked=p.pause_locked;o.dialogue=p.dialogue;
    return o;
}
// Per-boot summary rows commit each segment before requesting the next process.
bool write_evidence(bool& passed){
    const unsigned base=resume.reentries*(tour::kMaxReports+2);
    const bool append=resume.reentries!=0;
    const int level=journey_run?0:tour::kTour[current].id;
    char path[96];
    std::snprintf(path,sizeof path,FT_OUTPUT "/level-%02d.csv",level);
    FILE* f=std::fopen(path,append?"ab":"wb");
    if(!f)return false;
    static char buffer[16384];std::setvbuf(f,buffer,_IOFBF,sizeof buffer);
    bool ok=append || (std::fputs("window,action,observed_level,area,character,scene,frame,end_tick,update_ticks,render_ticks,bank_ticks,gpu_us,error,"
        "package_sd_reads,package_sd_bytes,package_play_sd_reads,preload_misses",f)>=0 &&
        sm64ds::forge::Phases::write_header(f));
    unsigned counts[tour::kMaxReports+2]{};
    bool errors=false;
    for(unsigned i=0;i<written && ok;++i){
        const auto& v=frames[i];const auto& w=windows_info[v.window];
        ++counts[v.window];errors|=v.error!=0;
        ok=std::fprintf(f,"%u,%s,%d,%d,%d,%lu,%llu,%llu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu",
            base+v.window,w.name?w.name:"incomplete",w.level,w.area,w.character,
            (unsigned long)v.scene,(unsigned long long)v.frame,(unsigned long long)v.end,
            (unsigned long)v.update,(unsigned long)v.render,(unsigned long)v.bank,
            (unsigned long)v.gpu_us,(unsigned long)v.error,(unsigned long)v.sd_reads,(unsigned long)v.sd_bytes,
            (unsigned long)v.play_sd_reads,(unsigned long)v.misses)>0 && v.phases.write(f);
    }
    if(std::fclose(f)!=0)ok=false;
#ifdef SM64DS_FORGE_ACTOR_PROFILE
    if(!sm64ds_forge_actor_profile_write(level,base,append))ok=false;
#endif
    std::snprintf(path,sizeof path,FT_OUTPUT "/states-%02d.csv",level);
    f=std::fopen(path,append?"ab":"wb");
    if(!f)return false;
    ok=(append || std::fputs("window,action,updates,controlled,paused,start_x,start_y,start_z,end_x,end_y,end_z,airborne_jump_updates,reported\n",f)>=0) && ok;
    bool jump_verified=true;
    for(unsigned i=1;i<=windows;++i){
        const auto& w=windows_info[i];
        if(w.reported && w.measure_jump && (level==6 || level==7) && !w.airborne_updates)jump_verified=false;
        ok=std::fprintf(f,"%u,%s,%u,%u,%u,%ld,%ld,%ld,%ld,%ld,%ld,%d,%d\n",base+i,w.name?w.name:"incomplete",
            w.observed_updates,w.controlled_updates,w.paused_updates,long(w.start_x),long(w.start_y),
            long(w.start_z),long(w.end_x),long(w.end_y),long(w.end_z),
            w.measure_jump?int(w.airborne_updates):-1,int(w.reported))>0 && ok;
    }
    if(std::fclose(f)!=0)ok=false;
    unsigned intervals=0,empty=0;
    bool empty_report=false;
    for(unsigned i=1;i<=windows;++i){
        if(counts[i]>1)intervals+=counts[i]-1;
        else{++empty;empty_report|=windows_info[i].reported;}
    }
    resume.failed|=overflow || errors || !jump_verified || (empty_report && !journey_run);
    prior_intervals+=intervals;
    const bool missing=!journey_run && observed_mask!=((1u<<limit())-1);
    passed=ok && finished && !failure && !missing && !resume.failed && prior_intervals>=ft_frames();
    const bool new_summary=current==first && !append;
    f=std::fopen(FT_OUTPUT "/summary.csv",new_summary?"wb":"ab");
    if(!f)return false;
    if(new_summary)ok=std::fputs("level,reports,windows,intervals,empty_windows,overflow,render_errors,verdict,detail,boot,transition_action,missing_actions\n",f)>=0 && ok;
    const char* verdict=reenter?"reenter":failure || resume.failed?"fail":missing?"partial":passed?"pass":"fail";
    const char* detail=failure?failure:transition?"left level or lost player":
        !jump_verified?"jump stayed grounded":resume.failed?"invalid capture":
        missing?"entrance observations missing":prior_intervals<ft_frames()?"insufficient intervals":"";
    ok=std::fprintf(f,"%d,%u,%u,%u,%u,%d,%d,%s,%s,%u,%s,",level,reports,windows,intervals,
        empty,int(overflow),int(errors),verdict,detail,resume.reentries,transition_action)>0 && ok;
    if(!journey_run){
        for(unsigned i=0;i<limit();++i)if(!(observed_mask&(1u<<i)))
            ok=std::fprintf(f,"%s ",tour::kScript[i].id)>0 && ok;
    }
    ok=std::fputc('\n',f)!=EOF && ok;
    return std::fclose(f)==0 && ok;
}
}

void sm64ds_forge_frame(const sm64ds::render::FrameTiming& r){
    const auto w=active_window.load();
    if(!w)return;
    if(written==sizeof(frames)/sizeof(*frames)){overflow=true;return;}
    Sm64dsPackageIo io{};if(sm64ds_package_io)sm64ds_package_io(&io);
    frames[written++]={r.frame,r.end,w,u32(r.update),u32(r.end-r.start),u32(r.bank_load),
        r.previous_gpu_us,r.error,u32(r.scene),io.sd_reads,io.sd_bytes,io.play_sd_reads,io.misses,sm64ds::forge::Phases(r)};
}

extern "C" void sm64ds_test_mode_boot(){
    bool new_model=false;
    if(R_FAILED(APT_CheckNew3DS(&new_model))){stop("console model unknown");return;}
    if(!read_case()){stop("recovery: invalid Forge stage/progress");return;}
    // The level tour's budgets are the Old 3DS's; a journey also runs on the New.
    if(new_model && !journey_run){stop("Old 3DS required");return;}
    started=true;
    if(journey_run){journey.start(skip_run);return;}
    runner.start(tour::tour_spot(current),true,false,resume);
    runner.limit_steps(steps);
    runner.set_zones(nullptr,0);
}
extern "C" void sm64ds_test_mode_update(){
    if(!started || quit.load())return;
    ++updates;
    const auto o=observe();
    const unsigned index=active_window.load();
    const bool in_level=o.scene==3 && o.level==tour::kTour[current].id && o.player;
    if(index && (journey_run || in_level)){
        auto& w=windows_info[index];
        w.end_x=o.x;w.end_y=o.y;w.end_z=o.z;
        ++w.observed_updates;w.paused_updates+=o.paused;w.controlled_updates+=o.control;
        if(w.measure_jump){
            Sm64dsTestPlayerState state{};
            if(sm64ds_test_game_player_state(o.scene,&state) && state.in_air)++w.airborne_updates;
        }
    }
    if(journey_run){
        const auto c=journey.update({o,sm64ds_title_menu_state()});
        inject=c.inject;pad=c.pad;
        if(c.window)open_window(o);
        if(c.action==tour::JourneyAction::report)close_window(journey.report_step().id,o);
        if(journey.finished())stop(journey.failure()?journey.failure():
            reports<journey.expected_reports()?"incomplete journey":
            skip_run && journey.skip_presses()<4?"opening skip not pressed":nullptr);
        return;
    }
    const auto before=runner.stage();
    const unsigned step=runner.step();
    const auto c=runner.update(o);
    ran|=runner.stage()==tour::Runner::Stage::run;
    // Runner also permits an in-process respawn. Forge needs a clean retail
    // start for an actor lost from an entrance that has already been played.
    const bool lost=ran && (before==tour::Runner::Stage::run || before==tour::Runner::Stage::settle) &&
        !in_level;
    if(c.action==tour::Action::reenter || lost){
        transition=true;
        const bool playing=before==tour::Runner::Stage::run && step<limit();
        transition_action=playing?tour::kScript[step].id:step && step<=limit()?tour::kScript[step-1].id:"";
        next_step=c.action==tour::Action::reenter?runner.resume_step():step+unsigned(playing);
        if(playing && !(observed_mask&(1u<<step))){
            // Preserve even an input that exited before its timing window.
            if(!active_window.load()){
                if(windows+1>=sizeof(windows_info)/sizeof(*windows_info)){stop("too many windows");return;}
                windows_info[++windows].name=tour::kScript[step].id;
            }
            if(retried_step!=int(step)){next_step=step;retried_step=int(step);}
        }
        reenter=next_step<limit() && resume.reentries<tour::kMaxReentries;
        stop(nullptr);
        return;
    }
    if(step!=runner.step() && c.action!=tour::Action::report)active_window.store(0);
    inject=c.inject;pad=c.pad;
    if(c.window)open_window(o);
    switch(c.action){
        case tour::Action::start_file:sm64ds_test_game_start_file(tour::kTour[current].id,-1);break;
        case tour::Action::set_character:sm64ds_test_game_set_character(runner.home().character);break;
        case tour::Action::teleport:{
            const auto& s=runner.target();
            runner.teleport_result(s.position && sm64ds_test_game_teleport(o.scene,s.area,s.x,s.y,s.z,s.angle));
            break;
        }
        case tour::Action::report:
            if(!runner.report_step() || o.level!=tour::kTour[current].id || o.scene!=3 || !o.player){
                stop("wrong scene/player during report");return;
            }
            close_window(runner.report_step()->id,o);
            if(!failure)observed_mask|=1u<<step;
            break;
        default:break;
    }
    if(runner.stage()==tour::Runner::Stage::done)
        stop(runner.failure());
}
// A refusal from sm64ds_test_mode_boot (e.g. "Old 3DS required") quits before
// the first image, so the runtime then reports "no game updates": keep the
// harness's own reason (BUILD168 hardware runs showed only the runtime's).
extern "C" void sm64ds_test_mode_boot_failed(const char* why){if(!failure)stop(why);}
extern "C" int sm64ds_test_mode_pending(){return 1;}
extern "C" void sm64ds_test_mode_scan(std::uint32_t,std::uint32_t){}
extern "C" int sm64ds_test_mode_keys(std::uint32_t* held){*held=pad.held;return inject;}
extern "C" int sm64ds_test_mode_circle(int* x,int* y){*x=pad.sx;*y=pad.sy;return inject;}
extern "C" int sm64ds_test_mode_cstick(int* x,int* y){*x=pad.cx;*y=pad.cy;return inject;}
extern "C" int sm64ds_test_mode_touch(int* x,int* y){*x=pad.touch?pad.tx:0;*y=pad.touch?pad.ty:0;return inject;}
extern "C" std::uint32_t sm64ds_test_mode_strip(const std::uint32_t**){return 0;}
extern "C" std::uint32_t sm64ds_test_mode_panel(const std::uint32_t**){return 0;}
extern "C" bool __real_aptMainLoop();
extern "C" bool __wrap_aptMainLoop(){
    sm64ds_watchdog_host_stage(SM64DS_WATCH_HOST_APT);
    const bool run=!quit.load() && __real_aptMainLoop();
    sm64ds_watchdog_host_stage(SM64DS_WATCH_HOST_HOOK);
    return run;
}
extern "C" int sm64ds_forge_main_result(int game_result){
    if(!started){ft_finish(0,failure?failure:"game failed before Forge boot");return 1;}
    if(game_result || !finished || failure){
        reenter=false;
        if(game_result)failure="game returned an error";
        if(!finished && !failure)failure="game stopped before script finished";
    }
    bool passed=false;
    if(!write_evidence(passed)){ft_finish(0,"recovery: cannot persist Forge evidence");return 1;}
    if(!passed && !reenter)++prior_failures;
    if(reenter || (finished && current+1<first+levels)){
        FILE* f=std::fopen(FT_OUTPUT "/progress.txt","wb");
        if(!f){ft_finish(0,"recovery: cannot write Forge progress");return 1;}
        const bool wrote=reenter?
            std::fprintf(f,"%d %d %u %u %x %d %u %u\n",current,prior_failures,next_step,
                resume.reentries+1,observed_mask,retried_step,prior_intervals,resume.failed)>0:
            std::fprintf(f,"%d %d\n",current+1,prior_failures)>0;
        if(std::fclose(f) || !wrote){ft_finish(0,"recovery: cannot persist Forge progress");return 1;}
        aptSetChainloaderToSelf();
        return 0;
    }
    return ft_finish(!prior_failures && finished,"SM64DS gameplay; see summary.csv")?0:1;
}
