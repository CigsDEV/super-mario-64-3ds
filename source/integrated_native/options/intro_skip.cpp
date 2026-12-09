#include "intro_skip.hpp"
#include <atomic>
#include <cstdint>
extern "C" {
extern uintptr_t data_0209fc48;      // running Kuppa script (0: none)
extern signed char data_02092110;    // queued level, <0 once the stage initialised it
extern unsigned char data_0209f5e8[]; // dScene_c colour fader (FaderColor)
void EndKuppaScript();
void StartFile(signed char,unsigned char);
void _ZN8SaveData17SetCharacterIntroEi(int);
void _ZN5Sound22StopLoadedMusic_Layer1Ej(unsigned);
}
namespace {
enhance::IntroSkipFlow opening;
// Read by the presentation path (game thread today; atomic so a worker read
// never tears).
std::atomic<int> darkness{0};
std::atomic<unsigned> hint_alpha{0};
void publish(){darkness.store(opening.darkness(),std::memory_order_relaxed);hint_alpha.store(opening.hint_alpha(),std::memory_order_relaxed);}
}
extern "C" void sm64ds_intro_skip_begin(){opening.begin();publish();}
extern "C" bool sm64ds_opening_map(){return opening.opening_active()&&data_0209fc48;}
// BUILD182: the opening places the three brothers (Player actors 1-3) at
// the garden pipe long before their scene, in Player::ST_LEVEL_ENTER. Lakitu's
// moat flight sees them ~8500 units away through the bridge arch: the game's
// clipper counts camera space in 1/8 units, keeps them "near" and they were
// drawn as a tiny Mario floating beside the castle wall. While the opening
// runs, a waiting brother farther than 3000 units from the camera is not drawn.
// Offsets: fBase_c actorID 0x0c; dActor_c mCamSpacePos 0x74 (fix12, world/8);
// Player mState 0x370, mPlayerNo 0x6d8 (include/Player.h, include/dActor_c.h).
extern "C" unsigned char data_ov002_021104b4[]; // Player::ST_LEVEL_ENTER
extern "C" bool sm64ds_opening_hidden_actor(uintptr_t actor){
 if(!actor||!sm64ds_opening_map())return false;
 const auto* a=reinterpret_cast<const unsigned char*>(actor);
 std::uint16_t id;__builtin_memcpy(&id,a+0x0c,2);if(id!=191)return false;
 if(a[0x6d8]==0)return false;
 const void* state;__builtin_memcpy(&state,a+0x370,sizeof state);
 if(state!=static_cast<const void*>(data_ov002_021104b4))return false;
 std::int32_t c[3];__builtin_memcpy(c,a+0x74,sizeof c);
 const std::int64_t limit=std::int64_t(3000/8)<<12;
 const std::int64_t d=std::int64_t(c[0])*c[0]+std::int64_t(c[1])*c[1]+std::int64_t(c[2])*c[2];
 return d>limit*limit;
}
extern "C" bool sm64ds_intro_skip_hint(){return opening.hint_visible();}
extern "C" unsigned sm64ds_intro_skip_hint_alpha(){return hint_alpha.load(std::memory_order_relaxed);}
extern "C" int sm64ds_intro_skip_darkness(){return darkness.load(std::memory_order_relaxed);}
// Input poll (once per game update). True while Start must not reach the game.
extern "C" bool sm64ds_intro_skip_input(bool held,bool pressed){
 const bool hidden=opening.poll(held,pressed,data_0209fc48!=0,data_02092110>=0);
 publish();return hidden;
}
// Top of ProcessKuppaScript (patched in by tools/prepare_integrated_render60.py).
// True: the opening was torn down here and the script must not run this update.
extern "C" bool sm64ds_intro_skip_script(){
 if(opening.music_fade_due())_ZN5Sound22StopLoadedMusic_Layer1Ej(enhance::IntroSkipFlow::fade_updates);
 const bool teardown=opening.script_step();
 publish();
 if(!teardown)return false;
 // Same order the opening's own ending uses: the script teardown (actors,
 // voice group) at its processor, then the file start. Only marks the opening
 // as seen in RAM; normal save ownership is unchanged.
 EndKuppaScript();
 _ZN8SaveData17SetCharacterIntroEi(7);
 StartFile(1,0);
 // StartFile queues the scene through white; the skip goes through black.
 *reinterpret_cast<std::uint16_t*>(data_0209f5e8+0xc)=0;
 return true;
}
