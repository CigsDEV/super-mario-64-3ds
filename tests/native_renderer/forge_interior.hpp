// Private Forge route for two entrances where forward input repeatedly led
// into a pit. These are separate observations from the ordinary entrance.
namespace interior {
constexpr int fixed=4096;

// One independent visit. Earlier reports belong to their original receipt.
struct ActionRange {
    unsigned first_step=0;
    bool select(int index,int levels,int begin){
        if((index!=19 && index!=25) || levels!=1 || begin<0 ||
           unsigned(begin)>=tour::kBaseSteps)return false;
        first_step=unsigned(begin);
        return true;
    }
    unsigned required()const{
        static_assert(tour::kBaseSteps<32,"an entrance must fit in the report mask");
        return ((1u<<tour::kBaseSteps)-1) & ~((1u<<first_step)-1);
    }
};

tour::Spot home(unsigned index){
    auto s=tour::tour_spot(index);
    s.area=0;s.position=true;
    if(s.level==20){
        s.x=-100*fixed;s.y=0;s.z=2000*fixed;s.angle=-32768;
    }else if(s.level==26){
        s.x=-1500*fixed;s.y=1300*fixed;s.z=1500*fixed;s.angle=0;
    }else s.position=false;
    return s;
}

bool place(const tour::Spot& s,const tour::Observation& o){
    if(!s.position || o.level!=s.level || o.area!=s.area)return false;
    std::int32_t y=0;
    if(!sm64ds_test_game_floor(s.x,s.y+64*fixed,s.z,&y) ||
       y<s.y-2*fixed || y>s.y+2*fixed)return false;
    return sm64ds_test_game_teleport(o.scene,s.area,s.x,y+2*fixed,s.z,s.angle)!=0;
}
}
