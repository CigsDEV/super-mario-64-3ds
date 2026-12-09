#pragma once
namespace enhance {
// A held Start can reveal the hint, but never confirm its own request.
struct IntroSkip {
 bool active=false, hint=false, released=false;
 void begin(){active=true;hint=false;released=false;}
 void end(){active=hint=released=false;}
 bool update(bool held,bool pressed){
  if(!active)return false;
  if(!held)released=true;
  if(!pressed)return false;
  if(!hint){hint=true;released=false;return false;}
  if(!released)return false;
  end();return true;
 }
};

// The whole opening skip (beta-03 crashed when the scene was torn down from
// the input poll while the opening's music and voices still played):
//  watching  first Start shows the hint (fading in), a second one confirms;
//  fading    the opening keeps running while the screens go to black and its
//            music fades out; once quiet, script_step() asks the opening's
//            own script processor (where its natural ending runs) to tear it
//            down and start the file;
//  loading   black until the game reports the next level initialised;
//  settling  the black lifts over the game's own fade-in from black.
// Start never reaches the game from confirmation until it is released after
// the new scene settled, so it cannot open the pause menu mid-transition.
struct IntroSkipFlow {
 enum Phase:unsigned char {idle,watching,fading,loading,settling};
 static constexpr int hint_updates=10,fade_updates=16,quiet_updates=6,settle_updates=12,load_timeout=900;
 Phase phase=idle;IntroSkip input;int frames=0,hint_frames=0;bool pending_seen=false;
 void begin(){phase=watching;input.begin();frames=hint_frames=0;pending_seen=false;}
 void cancel(){phase=idle;input.end();frames=hint_frames=0;pending_seen=false;}
 // Once per input poll. script_running: the opening's script is still active.
 // pending: the game has a level load queued (cleared by the new stage).
 // True while Start must stay hidden from the game.
 bool poll(bool held,bool pressed,bool script_running,bool pending){
  switch(phase){
   case idle:return false;
   case watching:
    if(!script_running){cancel();return false;} // the opening ended by itself
    if(input.hint&&hint_frames<hint_updates)++hint_frames;
    if(input.update(held,pressed)){phase=fading;frames=0;}
    return true;
   case fading:
    // The opening finished on its own during the fade: wait for its load.
    if(!script_running){phase=loading;frames=0;pending_seen=pending;}
    return true;
   case loading:
    if(pending)pending_seen=true;
    if((pending_seen&&!pending)||++frames>=load_timeout){phase=settling;frames=0;}
    return true;
   case settling:
    if(frames<settle_updates)++frames;
    if(frames>=settle_updates&&!held){cancel();return false;}
    return true;
  }
  return false;
 }
 // From the opening's script processor, once per update. True exactly once:
 // the caller tears the opening down there and starts the file.
 bool music_fade_due() const {return phase==fading&&frames==0;}
 bool script_step(){
  if(phase!=fading)return false;
  if(frames<fade_updates+quiet_updates){++frames;return false;}
  phase=loading;frames=0;pending_seen=false;return true;
 }
 // 0 (none) .. 16 (black), applied over both screens.
 int darkness() const {
  switch(phase){
   case fading:return frames>=fade_updates?16:frames*16/fade_updates;
   case loading:return 16;
   case settling:return 16-frames*16/settle_updates;
   default:return 0;
  }
 }
 // 0..255 opacity of the hint text.
 unsigned hint_alpha() const {
  if(phase==fading)return 255;
  if(phase!=watching||!input.hint)return 0;
  return unsigned(hint_frames*255/hint_updates);
 }
 bool hint_visible() const {return (phase==watching&&input.hint)||phase==fading;}
 bool opening_active() const {return phase==watching||phase==fading;}
};
}
