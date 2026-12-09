// BUILD174: the 3DS title logo (see title_logo.hpp).
#include "title_logo.hpp"
#include "title_logo_3ds.hpp"
#include <cstring>

namespace title_logo {
namespace {
static_assert(kWidth==title_logo_3ds::width&&kHeight==title_logo_3ds::height,"logo framing");
static_assert(kCanvasX+kWidth<=kCanvasSize&&kCanvasY+kHeight<=kCanvasSize,"logo inside its canvas");
std::uint16_t g_loading[kWidth*kHeight];
bool g_loading_ready=false;
}

const std::uint16_t* loading_pixels() noexcept {
    if(!g_loading_ready){
        for(unsigned i=0;i<kWidth*kHeight;++i){
            const std::uint32_t c=title_logo_3ds::rgba[i];
            g_loading[i]=(c&255u)>=128u?std::uint16_t(0x8000u|(c>>27&31u)<<10|(c>>19&31u)<<5|(c>>11&31u)):0;
        }
        g_loading_ready=true;
    }
    return g_loading;
}
}

extern "C" const std::uint32_t* sm64ds_canvas_picture(std::uint32_t bank,unsigned geometry[6]) {
    using namespace title_logo;
    if(bank!=kCanvasBank||!geometry)return nullptr;
    const unsigned g[6]={kWidth,kHeight,kCanvasX,kCanvasY,kCanvasSize,kCanvasSize};
    std::memcpy(geometry,g,sizeof(g));
    return title_logo_3ds::rgba;
}
