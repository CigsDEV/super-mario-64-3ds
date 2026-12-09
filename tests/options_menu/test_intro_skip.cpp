#include "intro_skip.hpp"
#include <cassert>
int main(){
 enhance::IntroSkip s;
 assert(!s.update(true,true));s.begin();
 assert(!s.update(true,true)&&s.hint);
 for(int i=0;i<120;++i)assert(!s.update(true,i%10==0));
 assert(!s.update(false,false));assert(s.update(true,true));
 assert(!s.active&&!s.hint);assert(!s.update(true,true));
 s.begin();s.update(true,true);s.end();assert(!s.update(true,true));
 s.begin();assert(!s.hint);assert(!s.update(false,false));assert(!s.update(true,true));
 assert(!s.update(false,false));assert(s.update(true,true));

 // Whole flow: hint fades in, confirm, fade to black while the script runs,
 // teardown exactly once from the script processor, black while loading,
 // lift after the new stage, Start hidden until released.
 using F=enhance::IntroSkipFlow;F f;
 assert(!f.poll(true,true,true,false)&&f.darkness()==0); // idle: Start reaches the game
 f.begin();assert(f.opening_active()&&f.hint_alpha()==0);
 assert(f.poll(true,true,true,false)&&f.hint_visible()&&f.hint_alpha()<255); // hint, hidden
 for(int i=0;i<F::hint_updates;++i)f.poll(false,false,true,false);
 assert(f.hint_alpha()==255&&f.phase==F::watching&&!f.script_step());
 assert(f.poll(true,true,true,false)&&f.phase==F::fading); // confirm
 assert(f.music_fade_due());
 int prev=-1,teardowns=0;
 for(int i=0;i<F::fade_updates+F::quiet_updates+1;++i){
  assert(f.poll(i%3==0,i%3==0,true,false)); // mashing Start never leaks
  const bool t=f.script_step();teardowns+=t;
  assert(f.darkness()>=prev);prev=f.darkness();
  if(i==0)assert(!f.music_fade_due());
 }
 assert(teardowns==1&&f.phase==F::loading&&f.darkness()==16);
 assert(!f.script_step());
 // StartFile queued the level: black until the stage clears the request.
 for(int i=0;i<30;++i){assert(f.poll(true,i==5,false,true));assert(f.darkness()==16);}
 assert(f.poll(true,false,false,false)&&f.phase==F::settling);
 prev=17;for(int i=0;i<F::settle_updates;++i){assert(f.poll(true,false,false,false));assert(f.darkness()<prev);prev=f.darkness();}
 assert(f.darkness()==0&&f.phase==F::settling); // still held: hidden
 assert(!f.poll(false,false,false,false)&&f.phase==F::idle);
 assert(!f.poll(true,true,false,false)); // later presses reach the game

 // The opening ending by itself during the fade still lifts the black.
 f.begin();f.poll(true,true,true,false);f.poll(false,false,true,false);f.poll(true,true,true,false);
 assert(f.phase==F::fading);f.script_step();
 assert(f.poll(false,false,false,true)&&f.phase==F::loading);
 assert(f.poll(false,false,false,false)&&f.phase==F::settling);
 // ...and a level that never reports itself times out instead of staying black.
 f.begin();f.poll(true,true,true,false);f.poll(false,false,true,false);f.poll(true,true,true,false);
 for(int i=0;i<=F::fade_updates+F::quiet_updates;++i)f.script_step();
 assert(f.phase==F::loading);
 for(int i=0;i<F::load_timeout;++i)f.poll(false,false,false,false);
 assert(f.phase==F::settling);
 // The opening ending before any confirmation just retires the hint.
 f.begin();f.poll(true,true,true,false);assert(!f.poll(false,false,false,false)&&f.phase==F::idle&&!f.hint_visible());
}
