// Private hardware photo route. A room uses one retail entrance and one boot.
// All views use the game's player, camera and renderer.
#include <cmath>
#include "gallery_sites.inc"

namespace gallery {
unsigned first_site(int room) {
    for (unsigned i = 0; i < sizeof(sites)/sizeof(*sites); ++i)
        if (sites[i].room == room) return i;
    return sizeof(sites)/sizeof(*sites);
}
bool enabled=false, visiting=false;
unsigned site=0, view=0, tick=0;
bool incomplete=false;
std::uint64_t since=0;

bool place(const Site& s, const tour::Observation& o) {
    if (o.level!=s.level || o.area!=s.area || !o.control) return false;
    // For floor paintings, approach from the edge. Wall paintings face local +Z.
    const double yaw=s.yaw*(6.283185307179586/65536.);
    const double distance=s.pitch ? s.height+180. : 260.;
    const double side=view==1 ? -150. : view==2 ? 150. : 0.;
    const double dx=std::sin(yaw)*distance+std::cos(yaw)*side;
    const double dz=std::cos(yaw)*distance-std::sin(yaw)*side;
    const int x=int(std::lround((s.x+dx)*4096)), z=int(std::lround((s.z+dz)*4096));
    std::int32_t y=0;
    if (!sm64ds_test_game_floor(x,(s.y+350)*4096,z,&y) || std::abs(double(y)/4096-s.y)>900)
        return false;
    const int angle=int(std::lround(std::atan2(-dx,-dz)*(65536./6.283185307179586)));
    return sm64ds_test_game_teleport(o.scene,s.area,x,y+8192,z,angle)!=0;
}
void update(const tour::Observation& o) {
    const auto& s=sites[site];
    inject=true;pad={};
    bool ok=false;
    if (tick==0 && place(s,o)) {tick=1;return;}
    if (tick>0 && tick<75) {
        if (tick>=3 && tick<=6)pad.held=tour::kL;
        if (tick==45)since=svcGetSystemTick();
        ++tick;return;
    }
    char label[40];
    std::snprintf(label,sizeof label,"a%02d-p%02u-v%u",s.area,site,view);
    if (tick && o.level==s.level && o.area==s.area && o.player && o.control) {
        visual_since=since;
        ok=record_visual(s.level,label,o,0);
    }
    auto* f=std::fopen(FT_OUTPUT "/gallery.csv","ab");
    if (!f) {stop("gallery ledger unavailable");return;}
    const bool wrote=std::fprintf(f,"%u,%d,%d,%u,%s,%d,%d,%d,%d,%d,%d,%d\n",
        site,s.level,s.area,view,label,s.x,s.y,s.z,o.x,o.y,o.z,int(ok))>0;
    if (std::fclose(f)!=0 || !wrote) {stop("gallery ledger write failed");return;}
    incomplete|=!ok;
    tick=0;since=0;
    if (++view<3) return;
    view=0;++site;
    if (site==sizeof(sites)/sizeof(*sites) || sites[site].room!=current)
        stop(incomplete?"missing painting view":nullptr);
}
}
