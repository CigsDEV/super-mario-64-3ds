// The first three views keep the original camera offsets. For the fourth,
// follow the floor away from the painting and stop at the first gap or ledge.
// Retain the furthest supported position. The normal placement check runs
// again before teleporting in the current area.
static double gallery_wide_distance(const Site& s, double yaw, double near_distance) {
    const double wanted=std::min(1800.,std::max(near_distance+360.,s.height*1.65));
    double supported=0.;
    std::int32_t last_y=0;
    for(double distance=near_distance;distance<=wanted;distance+=60.){
        const auto x=static_cast<std::int32_t>(std::lround((s.x+std::sin(yaw)*distance)*4096.));
        const auto z=static_cast<std::int32_t>(std::lround((s.z+std::cos(yaw)*distance)*4096.));
        std::int32_t y=0;
        if(!sm64ds_test_game_floor(x,(s.y+350)*4096,z,&y) ||
           std::abs(double(y)/4096.-s.y)>900. ||
           (supported && std::abs(double(y)-last_y)>240.*4096.))break;
        supported=distance;
        last_y=y;
    }
    return supported>=near_distance+120.?supported:0.;
}

static bool save_gallery_room(unsigned room, const Site& first, unsigned pairs,
                              bool passed, const char* reason) {
    auto* f=std::fopen(FT_OUTPUT "/gallery-rooms.txt","ab");
    if(!f)return false;
    const bool ok=std::fprintf(f,"room=%u level=%d area=%d pairs=%u result=%s detail=%s\n",
        room,first.level,first.area,pairs,passed?"pass":"fail",reason?reason:"")>0;
    return std::fclose(f)==0 && ok;
}
