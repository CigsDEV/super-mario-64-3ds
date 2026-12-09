#include "renderer/entry_cover.hpp"
#include <cassert>
int main(){
 using C=entry_cover::Cover;C c;
 assert(c.apply(-3)==-3&&c.amount()==0);
 // White entry: solid until warm, then until ten on-time updates.
 c.begin(+1,false);assert(c.apply(0)==16&&c.apply(-16)==16);
 for(int i=0;i<40;++i){c.update(true);assert(c.amount()==16);} // not warm yet
 c.warmed();
 for(unsigned i=0;i+1<C::stable_needed;++i){c.update(i!=3);assert(c.phase==C::holding);} // a stall restarts the count
 unsigned n=0;while(c.phase==C::holding){c.update(true);++n;}
 assert(n==C::stable_needed-5&&c.phase==C::releasing); // five on-time updates followed the stall
 int prev=17;for(unsigned i=0;i<C::release_updates;++i){assert(c.amount()<prev||i==0);prev=c.amount();c.update(true);}
 assert(c.phase==C::idle&&c.apply(5)==5);
 // The game's own brighter tone is never darkened by a white cover.
 c.begin(+1,true);assert(c.apply(16)==16);
 // Black entry (castle iris): darker game tones stay; brighter become black.
 c.begin(-1,true);assert(c.apply(0)==-16&&c.apply(8)==-16&&c.apply(-16)==-16);
 // Never held forever.
 c.begin(-1,false);for(unsigned i=0;i<C::max_hold;++i)c.update(false);
 assert(c.phase==C::releasing);
 c.cancel();assert(c.amount()==0);
}
