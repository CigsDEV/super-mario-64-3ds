// Run one boot per host process. Only the platform, game observations and
// worker clock are fixtures. The Runner, Forge hooks and CSV writer are real.
#include "forge_gameplay.cpp"
#include <cstdlib>

namespace {
int scene=1, level=-1, character=-1;
bool chain=false;
}
extern "C" unsigned sm64ds_render60_scene(){return scene;}
extern "C" int sm64ds_title_menu_state(){return -1;}
extern "C" void sm64ds_watchdog_host_stage(unsigned){}
extern "C" bool __real_aptMainLoop(){return true;}
extern "C" unsigned ft_frames(){return 1;}
// data.sm64ds device counters (packed_assets_3ds.hpp): flat during play.
extern "C" void sm64ds_package_io(Sm64dsPackageIo* out){*out={};out->sd_reads=12;out->sd_bytes=4096;out->phase=3;}
extern "C" int ft_finish(int pass,const char* detail){std::puts(detail);return pass;}
void aptSetChainloaderToSelf(){chain=true;}
extern "C" void sm64ds_test_game_start_file(int id,int){scene=3;level=id;}
extern "C" void sm64ds_test_game_set_character(int c){character=c;}
extern "C" int sm64ds_test_game_teleport(unsigned,int,int32_t,int32_t,int32_t,int){return 1;}
extern "C" void sm64ds_test_game_observe(unsigned,Sm64dsTestPlayer* p){
    p->present=p->body=p->control=scene==3;p->character=character;p->level=level;
}
extern "C" int sm64ds_test_game_player_state(unsigned,Sm64dsTestPlayerState* p){p->in_air=1;return 1;}

int main(int argc,char** argv){
    if(argc!=3)return 99;
    const int trigger=std::atoi(argv[1]), after=std::atoi(argv[2]);
    sm64ds_test_mode_boot();
    int age=0;
    for(unsigned tick=1;__wrap_aptMainLoop() && tick<30000;++tick){
        const bool at_step=int(runner.step())==trigger && runner.stage()==tour::Runner::Stage::run;
        if(at_step && ++age==std::abs(after)){
            if(after<0)scene=0;
            else level=2;
        }
        sm64ds_test_mode_update();
        // Every boot starts its own counters at zero. The interrupted window
        // deliberately gets no worker rows.
        if(!at_step || after>tour::kScript[trigger].report){
            sm64ds::render::FrameTiming f{};f.frame=tick;f.end=tick*1000;
            sm64ds_forge_frame(f);
        }
    }
    const int rc=sm64ds_forge_main_result(0);
    return chain?42:rc;
}
