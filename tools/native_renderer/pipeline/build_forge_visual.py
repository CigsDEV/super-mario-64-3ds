#!/usr/bin/env python3
"""Link private LCD capture against a verified, numbered gameplay build."""
import argparse
import csv
import fcntl
import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory

import build_numbered_gameplay as numbered
from build_forge_gameplay import OUT, ROOT, replace_once, run, sha
from build_sd_journey import link

TESTS = ROOT / "tests/native_renderer"
BASE = "SM64DS-BUILD150-Forge-Reentry"
NAME = BASE + "-Visual"


def visual_driver():
    # Keep the numbered driver's source and debug line numbers reproducible.
    # The added paths run exclusively in dedicated visual stages.
    driver = (TESTS / "forge_gameplay.cpp").read_text()
    driver = replace_once(driver, "extern \"C\" unsigned sm64ds_render60_scene();",
                          '#include "forge_visual_stage.hpp"\nextern "C" unsigned sm64ds_render60_scene();')
    driver = replace_once(driver, "    journey_run=!", '''    visual=!std::strcmp(mode,"VISUAL") || !std::strcmp(mode,"JVISUAL");
    if(visual){
        if(n!=4 || steps!=0)return false;
        if(!std::strcmp(mode,"VISUAL")){std::strcpy(mode,"SM64DS");steps=2;}
        else std::strcpy(mode,"JOURNEY");
    }
    journey_run=!''')
    driver = replace_once(driver, "    ++windows;", '''    if(visual){visual_since=svcGetSystemTick();return;}
    ++windows;''')
    driver = replace_once(driver, "    if(active_window.exchange", '''    if(visual){
        ++reports;
        if(!record_visual(journey_run?0:tour::kTour[current].id,name,o,resume.reentries))resume.failed=1;
        return;
    }
    if(active_window.exchange''')
    driver = replace_once(driver, "    const unsigned base=resume.", '''    if(visual){
        passed=finished && !failure && !resume.failed && (journey_run ?
            visual_pairs==reports && reports>=tour::kJourneyPhase1Reports : observed_mask==3);
        FILE* f=std::fopen(FT_OUTPUT "/visual-levels.txt","ab");
        if(!f)return false;
        const int n=std::fprintf(f,"level=%u boot=%u pairs_this_boot=%u actions_mask=%x result=%s detail=%s\\n",
            unsigned(journey_run?0:tour::kTour[current].id),resume.reentries,visual_pairs,observed_mask,
            reenter?"reenter":passed?"pass":"fail",failure?failure:resume.failed?"capture failed":"");
        return std::fclose(f)==0 && n>0;
    }
    const unsigned base=resume.''')
    return replace_once(driver, '"SM64DS gameplay; see summary.csv"',
                        'visual?"SM64DS visual; see visual.csv and visual-levels.txt":"SM64DS gameplay; see summary.csv"')


def gallery_driver(tmp, wide=False):
    rows = list(csv.DictReader((ROOT / "docs/cuadros-old3ds.csv").open()))
    rooms = list(dict.fromkeys((row["level"], row["area"]) for row in rows))
    fields = ("level", "area", "x", "y", "z", "pitch", "yaw", "height")
    sites = []
    for row in rows:
        values = [rooms.index((row["level"], row["area"])), *(int(row[k]) for k in fields)]
        sites.append("{" + ",".join(map(str, values)) + "}")
    (tmp / "gallery_sites.inc").write_text(
        "struct Site {int room,level,area,x,y,z,pitch,yaw,height;};\n"
        "constexpr Site sites[]={" + ",".join(sites) + "};\n")
    if wide:
        header = (TESTS / "forge_gallery.hpp").read_text()
        header = replace_once(header, '#include "gallery_sites.inc"',
                              '#include "gallery_sites.inc"\n#include "forge_gallery_distance.hpp"')
        header = replace_once(header, '    const double side=view==1', '''    const double distance_for_view=view==3?gallery_wide_distance(s,yaw,distance):distance;
    if(!distance_for_view)return false;
    const double side=view==1''')
        header = replace_once(header, 'std::sin(yaw)*distance+', 'std::sin(yaw)*distance_for_view+')
        header = replace_once(header, 'std::cos(yaw)*distance-', 'std::cos(yaw)*distance_for_view-')
        header = replace_once(header, 'if (++view<3)', 'if (++view<4)')
        (tmp / "forge_gallery.hpp").write_text(header)
    driver = visual_driver()
    # Include after observe, renderer capture and the private driver state are defined.
    driver = replace_once(driver, "bool read_case(){", '#include "forge_gallery.hpp"\nbool read_case(){')
    driver = replace_once(driver, '    visual=!std::strcmp(mode,"VISUAL")',
        '    gallery::enabled=!std::strcmp(mode,"PAINT");\n'
        '    if(gallery::enabled){ if(first<0 || levels<1 || first>=' + str(len(rooms)) +
        ' || levels>' + str(len(rooms)) + '-first || steps)return false;std::strcpy(mode,"VISUAL"); }\n'
        '    visual=!std::strcmp(mode,"VISUAL")')
    driver = replace_once(driver, "    runner.start(tour::tour_spot(current),true,false,resume);",
        "    auto spot=tour::tour_spot(current);\n"
        "    if(gallery::enabled){gallery::site=gallery::first_site(current);"
        "spot.level=sites[gallery::site].level;spot.area=sites[gallery::site].area;spot.character=tour::kMario;}\n"
        "    runner.start(spot,true,false,resume);")
    driver = replace_once(driver, "    const unsigned index=active_window.load();",
        "    if(gallery::visiting){gallery::update(o);return;}\n    const unsigned index=active_window.load();")
    driver = replace_once(driver, "    if(c.window)open_window(o);\n    switch(c.action)",
        "    if(gallery::enabled && c.window){gallery::visiting=true;gallery::update(o);return;}\n"
        "    if(c.window)open_window(o);\n    switch(c.action)")
    driver = replace_once(driver, "sm64ds_test_game_start_file(tour::kTour[current].id,-1);",
        "if(gallery::enabled){const auto& s=sites[gallery::site];sm64ds_test_game_start_file(s.level,s.area);}"
        "else sm64ds_test_game_start_file(tour::kTour[current].id,-1);")
    driver = replace_once(driver, "if(visual){\n        passed=finished",
        "if(gallery::enabled){passed=finished && !failure && gallery::visiting && !gallery::incomplete;return true;}\n"
        "    if(visual){\n        passed=finished")
    driver=driver.replace("o.level==tour::kTour[current].id && o.player",
        "o.level==(gallery::enabled?sites[gallery::site].level:tour::kTour[current].id) && o.player")
    if wide:
        driver=replace_once(driver,"reenter=next_step<limit() && resume.reentries<tour::kMaxReentries;",
                            "reenter=false;")
        driver=replace_once(driver,"!gallery::incomplete;return true;}",
                            "!gallery::incomplete;return save_gallery_room(current,sites[gallery::first_site(current)],"
                            "visual_pairs,passed,failure);}")
    return driver


def ripple_driver(tmp):
    source = gallery_driver(tmp)
    source = replace_once(source, '#include "forge_gallery.hpp"',
                          '#include "forge_gallery.hpp"\n#include "forge_painting_ripple.hpp"')
    source = replace_once(source, 'gallery::enabled=!std::strcmp(mode,"PAINT");',
                          'if(n!=4 || std::strcmp(mode,"RIPPLE") || first!=0 || levels!=1 || steps)return false;gallery::enabled=true;')
    if source.count('gallery::update(o)') != 2:
        raise ValueError("Gallery update entry points changed")
    source = source.replace('gallery::update(o)', 'ripple::update(o)')
    return replace_once(source, 'reenter=next_step<limit() && resume.reentries<tour::kMaxReentries;', 'reenter=false;')


def ripple_capture(tmp, runtime, capture):
    # Compare each submitted pair of PICA triangles with the ordered vertices
    # of the original column strip while the live actor's wave is active.
    check = r'''    const auto appended=runtime->fr->append_quads(*data_ov080_0212775c[picture],state,work.data,count);
    if(picture==0 && mode==0 && appended==Error::none){
        unsigned errors=0, t=0;
        if(grid)for(unsigned x=0;x+1<cols;++x)for(unsigned y=0;y+1<rows;++y){
            const Vertex strip[]={point(x,y),point(x+1,y),point(x,y+1),point(x+1,y+1)};
            for(unsigned k=0;k<2;++k,++t){
                const unsigned expected[2][3]={{0,1,2},{2,1,3}},pica[2][3]={{0,1,2},{0,2,3}};
                bool found=false;
                for(unsigned shift=0;shift<3&&!found;++shift){
                    found=true;
                    for(unsigned v=0;v<3;++v)found&=std::memcmp(&strip[expected[k][(v+shift)%3]],
                        &work.data[(t/2)*4+pica[k][v]],sizeof(Vertex))==0;
                }
                errors+=!found;
            }
        }
        sm64ds_forge_ripple_submit(runtime->frames+1,self[0x1b6]|(unsigned(self[0x1b7])<<8),grid?t:2,errors);
    }'''
    body=replace_once(Path(runtime["source"]).read_text(),
        '    runtime->fr->append_quads(*data_ov080_0212775c[picture],state,work.data,count);',check)
    body='#include <cstdint>\nextern "C" void sm64ds_forge_ripple_submit(std::uint64_t,unsigned,unsigned,unsigned);\n'+body
    text=replace_once(capture.read_text(), '#include "game_runtime.cpp"', body)
    text=replace_once(text,'    frame = last.frame;',
        '    frame = last.frame;\n    if(!sm64ds_forge_ripple_read(action,frame))return false;')
    src=tmp/'forge_ripple_runtime.cpp'
    src.write_text('#include <cstdint>\nextern "C" bool sm64ds_forge_ripple_read(const char*,std::uint64_t);\n'+text)
    return src


def wing_driver():
    source = replace_once(visual_driver(), "bool read_case(){", '#include "forge_wing.hpp"\nbool read_case(){')
    source = replace_once(source, '    visual=!std::strcmp(mode,"VISUAL")', '''    if(n!=4 || std::strcmp(mode,"WING") || first!=30 || levels!=1 || (steps!=0 && steps!=1))return false;
    wing::mario=steps==1;steps=0;std::strcpy(mode,"VISUAL");
    visual=!std::strcmp(mode,"VISUAL")''')
    source = replace_once(source, 'case tour::Action::start_file:sm64ds_test_game_start_file(tour::kTour[current].id,-1);',
                          'case tour::Action::start_file:wing::start();')
    source = replace_once(source, "    const auto o=observe();", "    const auto o=observe();\n    wing::observe(o);")
    source = replace_once(source, "reenter=next_step<limit() && resume.reentries<tour::kMaxReentries;", "reenter=false;")
    return replace_once(source, "if(!write_evidence(passed))", "if(!write_evidence(passed) || !wing::save())")


def build(tmp, gallery=False, number=150, letter_layers=False, wing=False, wide=False, cpu_planes=False, ripple=False):
    base = BASE if number == 150 else f"SM64DS-BUILD{number}-Forge-Tour"
    name = base + ("-Gallery-Wide" if wide else "-Wing" if wing else "-Letter" if letter_layers else "-Gallery" if gallery else "-Visual")
    if ripple:
        name = base + "-Ripple"
    if cpu_planes:
        name += "-CPU"
    seal = numbered.forge.HARDWARE.parent / f"build{number}"
    receipt = json.loads((seal / (base + ".json")).read_text())
    check = numbered.check
    check(sha(numbered.DIST / (base + ".cia")) == receipt["sha256"], "Gameplay CIA changed")
    if number == 150:
        check(receipt["sha256"] == "bd2526e553d9fc057e6eaf047e5eb08d43ba227e42efd156970d2e2629b70173",
              "Reentry CIA changed")
    units = json.loads((seal / "forge-compile.json").read_text())
    command = json.loads((seal / "forge-link.json").read_text())
    cxx = Path(command[0])
    os.environ.update(DEVKITPRO=str(cxx.parents[2]), DEVKITARM=str(cxx.parents[1]))
    runtime, = (u for u in units if Path(u["object"]).name == "forge-game_runtime.o")
    harness, = (u for u in units if Path(u["object"]).name == "forge-test_mode.o")
    original = seal / "forge-reentry-test_mode.o" if number == 150 else Path(harness["object"])
    command[command.index(harness["object"])] = str(original)
    baseline = tmp / (base + ".elf")
    link(command, tmp, baseline)
    check(sha(baseline) == receipt["elf_sha256"], "Reentry baseline relink differs")
    check(sha(Path(runtime["source"])) == runtime["sha256"], "Numbered renderer changed")
    # Compile at the original source path so that embedded debug paths agree.
    args = harness["arguments"].copy()
    driver_source = TESTS / "forge_gameplay.cpp"
    if number == 150:
        args[args.index("-c")+1] = str(driver_source)
    else:
        check(sha(Path(harness["source"])) == sha(driver_source), "Visual driver source differs from tour")
    args[args.index("-o")+1] = str(tmp / "baseline.o")
    if "-MF" in args:
        args[args.index("-MF")+1] = str(tmp / "baseline.d")
    run(*args)
    check(sha(tmp / "baseline.o") == sha(original), "Reentry source or headers changed")
    driver = tmp / "forge_visual_gameplay.cpp"
    driver.write_text(ripple_driver(tmp) if ripple else wing_driver() if wing else gallery_driver(tmp, wide) if gallery else visual_driver())
    portlibs = cxx.parents[2] / "portlibs/3ds"
    capture = TESTS / "forge_visual_runtime.cpp"
    if ripple:
        capture = ripple_capture(tmp, runtime, capture)
    if letter_layers:
        text = replace_once(capture.read_text(), '#include "port.h"', '#include "port.h"\n#include "forge_letter_layers.hpp"')
        text = replace_once(text, '    return ok;', '    if(ok && !std::strcmp(action,"intro-carta"))ok=save_letter_layers(frame);\n    return ok;')
        capture = tmp / "forge_letter_runtime.cpp"
        capture.write_text(text)
    sources = [(runtime, capture, runtime["object"]), (harness, driver, str(original))]
    if cpu_planes:
        entry, = (u for u in units if Path(u["object"]).name == "forge-game_entry.o")
        original_entry = Path(entry["source"])
        check(sha(original_entry) == entry["sha256"], "Numbered entry changed")
        cpu_entry = tmp / "forge_letter_cpu_entry.cpp"
        cpu_entry.write_text(replace_once(original_entry.read_text(), ' if(setenv("SM64DS_SAVE_PATH",FT_ROOT',
            ' if(setenv("SM64DS_NATIVE_GPU_PLANES","0",1))return 1;\n if(setenv("SM64DS_SAVE_PATH",FT_ROOT'))
        sources.append((entry, cpu_entry, entry["object"]))
    for unit, src, old in sources:
        args = unit["arguments"].copy()
        obj = tmp / (src.stem + ".o")
        args[args.index("-c")+1] = str(src)
        args[args.index("-o")+1] = str(obj)
        if "-MF" in args:
            args[args.index("-MF")+1] = str(obj.with_suffix(".d"))
        args[1:1] = ["-iquote", str(Path(unit["source"]).parent), * (["-I" + str(tmp)] if gallery or ripple else []), "-I" + str(TESTS), "-I" + str(portlibs / "include"),
                     "-fdebug-prefix-map=" + str(tmp) + "=forge-visual"]
        run(*args)
        command[command.index(old)] = str(obj)
    command.insert(command.index(str(portlibs / "lib/libz.a")), str(portlibs / "lib/libpng.a"))
    elf = tmp / (name + ".elf")
    # Alias numbering is per input list; use a fresh temporary link directory.
    links = tmp / "link"
    links.mkdir()
    link(command, links, elf)
    numbered.check_cache_code(cxx.with_name("arm-none-eabi-objdump"), elf, number)
    output = OUT / elf.name
    if output.exists():
        check(sha(output) == sha(elf), "Sealed visual ELF differs")
    else:
        os.link(elf, output)
    dest = numbered.DIST / "build150" if number == 150 else numbered.DIST
    dest.mkdir(exist_ok=True)
    numbered.package(output, True, tmp, number, dest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--gallery", action="store_true")
    mode.add_argument("--letter-layers", action="store_true")
    mode.add_argument("--letter-cpu", action="store_true", help="Capture the same letter frame using CPU 2x plane uploads")
    mode.add_argument("--wing-entry", action="store_true")
    mode.add_argument("--ripple", action="store_true")
    mode.add_argument("--gallery-wide", action="store_true")
    parser.add_argument("--build", type=int, choices=(150, 153, 154, 155, 157, 158), default=150)
    args = parser.parse_args()
    with (OUT / "build.lock").open("a") as lock, TemporaryDirectory(prefix="sm64ds-visual-") as temp:
        fcntl.flock(lock, fcntl.LOCK_EX)
        build(Path(temp).resolve(), args.gallery or args.gallery_wide, args.build, args.letter_layers or args.letter_cpu,
              args.wing_entry, args.gallery_wide, args.letter_cpu, args.ripple)
