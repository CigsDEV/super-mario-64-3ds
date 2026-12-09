"""Host-only fixtures for the private stage and its two completed-target PNGs."""
import csv
import os
from pathlib import Path
import shlex
import subprocess
import sys
from tempfile import TemporaryDirectory

from PIL import Image

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tools/native_renderer/pipeline"))
from build_forge_visual import visual_driver


def test_lcd_pair():
    with TemporaryDirectory() as temp:
        p = Path(temp)
        (p / "port.h").write_text('#define FT_ROOT "."\n#define FT_OUTPUT "."\n')
        # Only the renderer/device is a fixture. Compile the shipped pair writer.
        (p / "game_runtime.cpp").write_text("""
#include "frame_timeline.hpp"
#include <cassert>
#include <cstdlib>
using namespace sm64ds::render;
enum class Screen {top,bottom};
enum class Error {none,failed};
unsigned screen_width(Screen s){return s==Screen::top?400:320;}
void* linearMemAlign(size_t n,size_t){return std::malloc(n);}
void linearFree(void* p){std::free(p);}
struct {FrameTimeline timeline;} w, *worker=&w;
struct FakeRenderer {
    Error capture_rgb8(Screen s, unsigned char* dst, size_t n){
        if(s==Screen::bottom && std::getenv("FAIL_BOTTOM"))return Error::failed;
        assert(n==screen_width(s)*240*3);
        // Hardware byte stream starts at the lower left and runs up each column.
        for(unsigned x=0;x<screen_width(s);++x){
            for(unsigned h=0;h<240;++h){
                const bool right=x>=screen_width(s)/2, top=h>=120;
                *dst++=!top && !right ? 255 : 0; // blue lower left
                *dst++=right ? 255 : 0;          // green upper right
                *dst++=top != right ? 255 : 0;   // red upper left, yellow lower right
            }
        }
        return Error::none;
    }
};
struct {FakeRenderer renderer;} r,*runtime=&r;
""")
        (p / "probe.cpp").write_text("""
#include "forge_visual_runtime.cpp"
int main(){
    FrameTiming row{};row.start=7;row.frame=9;
    worker->timeline.push(row);
    std::uint64_t frame=0;
    assert(!sm64ds_forge_lcd_pair(6,"stale",8,frame));
    assert(sm64ds_forge_lcd_pair(6,"quieto",7,frame)!=bool(std::getenv("FAIL_BOTTOM")));
    assert(frame==9);
}
""")
        png = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "libpng"], text=True))
        subprocess.run(["c++", "-std=c++17", "-I", temp, "-I", HERE, "-I", ROOT / "source/native_renderer",
                        p / "probe.cpp", *png, "-o", p / "probe"], check=True)
        subprocess.run([p / "probe"], cwd=p, env={**os.environ, "FAIL_BOTTOM":"1"}, check=True)
        assert not list(p.glob("*.png")) and not list(p.glob("*.tmp"))
        subprocess.run([p / "probe"], cwd=p, check=True)
        for side, width in [("top",400), ("bottom",320)]:
            with Image.open(p / f"lcd-06-quieto-{side}.png") as im:
                assert im.format == "PNG" and im.mode == "RGB" and im.size == (width,240)
                for y in range(240):
                    for x in range(width):
                        assert im.getpixel((x,y)) == (
                            ((255,0,0), (0,255,0)), ((0,0,255), (255,255,0))
                        )[y>=120][x>=width//2]
        assert not list(p.glob("*stale*.png"))


def test_stages():
    with TemporaryDirectory() as temp:
        p = Path(temp)
        (p / "3ds.h").write_text("""
#pragma once
#include <cstdint>
using u32=uint32_t; using u64=uint64_t;
inline int APT_CheckNew3DS(bool* b){*b=false;return 0;}
inline u64 svcGetSystemTick(){return 10;}
#define R_FAILED(r) ((r)<0)
void aptSetChainloaderToSelf();
""")
        (p / "port.h").write_text("""#define FT_OUTPUT "."
extern "C" int ft_finish(int,const char*);
extern "C" unsigned ft_frames();
""")
        (p / "forge_gameplay.cpp").write_text(visual_driver())
        host = (HERE / "forge_reentry_host.cpp").read_text().replace(
            'extern "C" int sm64ds_title_menu_state(){return -1;}',
            '''extern "C" int sm64ds_title_menu_state(){
                if(updates<420)return 11;
                if(updates<650)return 0;
                if(updates<670)return 6;
                if(updates<900)return 0;
                return 11;
            }''').replace("    p->present=", """
    if(journey_run && updates>920){
        scene=3;level=1;
        const auto& wp=tour::kCastleRoute[journey.waypoint()];
        if(reports>=7){p->x=wp.x*4096;p->z=wp.z*4096;}
    }
    p->present=""").replace("p->level=level;", "p->level=level;if(journey_run && updates<2250)p->control=false;")
        (p / "host.cpp").write_text(host + """
#include <cassert>
static bool paused;
extern "C" int sm64ds_fresh_native_report_pause(int begin){
    assert(paused!=bool(begin));paused=begin;return 1;
}
bool sm64ds_forge_lcd_pair(unsigned,const char*,std::uint64_t,std::uint64_t& frame){
    assert(paused && !active_window.load() && !written);
    frame=updates;return !std::getenv("FAIL_READ");
}
""")
        exe = p / "host"
        subprocess.run(["c++","-std=c++17","-I",temp,"-I",HERE,"-I",ROOT / "source/native_renderer",
                        "-I", ROOT / "source/integrated_native/renderer",p / "host.cpp","-o",exe],check=True)
        def boot(step=-1, age=0, **env):
            return subprocess.run([exe,str(step),str(age)],cwd=p,capture_output=True,
                                  env={**os.environ,**env}).returncode
        def rows():
            with (p / "visual.csv").open() as f:
                return list(csv.DictReader(f))
        stage = p / "stage.txt"
        stage.write_text("VISUAL 0 50 0")
        for level in range(50):
            assert boot() == (42 if level<49 else 0)
        expected = [(str(i), a) for i in range(1,52) if i!=41 for a in ("quieto","camara-izquierda")]
        assert [(r["observed_level"],r["action"]) for r in rows()] == expected
        assert all(r["complete"]=="1" for r in rows())
        assert not list(p.glob("level-*.csv"))
        (p / "progress.txt").unlink()
        (p / "visual.csv").unlink()
        stage.write_text("JVISUAL 0 1 0")
        assert boot()==0
        assert [r["action"] for r in rows()] == [
            "titulo","menu","seleccion","intro-carta","intro-castillo","control","caminando","puerta","puerta-cerrada"]
        (p / "visual.csv").unlink()
        stage.write_text("VISUAL 2 1 0")
        assert boot(1,13)==42 and boot()==0
        assert [r["boot"] for r in rows()]==["0","1"]
        (p / "progress.txt").unlink()
        (p / "visual.csv").unlink()
        assert boot(FAIL_READ="1")==1 and all(r["complete"]=="0" for r in rows())
        (p / "visual.csv").unlink()
        stage.write_text("SM64DS 0 1 2")
        assert boot()==0 and not (p/"visual.csv").exists()
        assert len((p/"level-01.csv").read_text().splitlines()[0].split(","))==30
        stage.write_text("VISUAL 0 1 2")
        assert boot()==1 and not (p/"visual.csv").exists()


if __name__ == "__main__":
    test_lcd_pair()
    test_stages()
