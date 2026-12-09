#include "frame_timeline.hpp"
#include <cassert>
#include <cstring>
using namespace sm64ds::render;
int main(){
    FrameTimeline trace;assert(trace.size()==0);
    for(unsigned i=0;i<FrameTimeline::capacity+17;++i){FrameTiming r;r.frame=i;r.scene=i/200;
        r.start=1000ull*i;r.end=r.start+(i==1017?900:100);r.error=i==1000?4:0;r.endpoint=i%2;
        trace.push(r);}
    assert(trace.size()==FrameTimeline::capacity&&trace.at(0).frame==17&&trace.at(trace.size()-1).frame==1040);
    assert(trace.at(1000-17).error==4&&trace.at(1017-17).end-trace.at(1017-17).start==900);
    FILE* file=std::tmpfile();assert(file&&trace.write_csv(file));std::rewind(file);
    char line[1024];assert(std::fgets(line,sizeof line,file)&&std::strstr(line,"source_2d_ticks")&&std::strstr(line,"route_2d,native_2d_draws,fallback_2d,tone_2d,upload_2d_bytes,profiled,")&&
        std::strstr(line,",capture_skin,validate_lighting,preflight_models,preflight_2d,preflight_shadows\n"));
    unsigned lines=0;while(std::fgets(line,sizeof line,file))++lines;
    assert(lines==FrameTimeline::capacity&&std::fclose(file)==0);
    // BUILD164: the profile split closes the row, in header order.
    FrameTiming split;split.profiled=true;split.capture_models=3;split.capture={1,2,3,4,5,6};split.render_detail={7,8,9,10};
    file=std::tmpfile();assert(file&&FrameTimeline::write_row(file,split));std::rewind(file);
    assert(std::fgets(line,sizeof line,file)&&std::strstr(line,",0,0,0,1,3,1,2,3,4,5,6,7,8,9,10\n")&&std::fclose(file)==0);
}
