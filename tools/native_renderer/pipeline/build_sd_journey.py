#!/usr/bin/env python3
"""Build private SD JOURNEY fixtures. Build a numbered candidate or reproduce the original storage comparison."""
import argparse
import json
import os
from pathlib import Path
import shlex
import tempfile

import build_numbered_gameplay as numbered
from build_forge_gameplay import OUT, ROOT, replace_once, run, sha
from compiler_link import run_link
from verify_integrated_cia import cia_parts, code_identity, profile

HEADER = ROOT / "tests/native_renderer/forge_sd_journey.hpp"
TITLE = 0x000400000F7E5200
check = numbered.check


def stage_entry(seal, work, recipe, restart, reads=False):
    entry = Path(recipe["source"])
    check(entry == seal / "game_entry.cpp" and sha(entry) == recipe["sha256"], "Entry seal mismatch")
    text = replace_once(entry.read_text(), '#include "rom_setup_3ds.hpp"', '#include "forge_sd_journey.hpp"')
    text = replace_once(text, ' setenv("SM64DS_ASSET_ROOT","sdmc:/3ds/sm64ds/repo",1);', '')
    start = text.index(' ::mkdir("sdmc:/3ds",0777);')
    end = text.index('#ifdef SM64DS_NATIVE_TEST_BUILD', start)
    text = text[:start] + ''' if (::mkdir(forge_sd::directory,0777) && errno!=EEXIST) return 1;
 if (::chdir(forge_sd::directory)) return 1;
''' + text[end:]
    text = replace_once(text, "rom_setup_3ds::prepare()", "forge_sd::prepare()")
    text = replace_once(text, "if(!ft_begin())", "if(!forge_sd::isolate_sd() || !ft_begin())")
    text = replace_once(text, "return sm64ds_forge_main_result(game_main());", """int result = game_main();
    packed_assets::unmount();
    if (!forge_sd::cleanup() || packed_assets::mounted) {
        ft_finish(0,"Forge SD pack cleanup failed");
        return 1;
    }
    return sm64ds_forge_main_result(result);""")
    # The watchdog checks this sentinel directly with FS:USER, outside newlib.
    text = replace_once(text, "    if(std::strncmp(path,prefix,", '''    if(!std::strcmp(path,"/3ds/sm64ds/cuelgue-sin-salida.txt"))
        return fsMakePath(PATH_ASCII, FT_ROOT "/sd-journey/cuelgue-sin-salida.txt" + 5);
    if(std::strncmp(path,prefix,''')
    if restart:
        text = replace_once(text, '#include "forge_sd_journey.hpp"', '#include "forge_sd_journey.hpp"\n#include "forge_sd_result.hpp"')
        text = replace_once(text, "    for(const char* path:{FT_ROOT", "    const int cleanup=forge_sd_result::resume();\n    if(cleanup>=0)return cleanup;\n    for(const char* path:{FT_ROOT")
        a = text.index("    packed_assets::unmount();", text.index("int result = game_main();"))
        b = text.index("    return sm64ds_forge_main_result(result);", a)
        text = text[:a] + "    forge_sd_result::finishing_game=true;\n" + text[b:]
    if reads:
        text = replace_once(text, '#include "forge_sd_journey.hpp"',
                            '#include "forge_sd_journey.hpp"\n#include "forge_sd_reads.hpp"')
        text = replace_once(text, ' rom_setup_3ds::log_memory("loading-resources-released");',
                            ' if(sd_reads::requested()){const bool ok=sd_reads::run();'
                            'packed_assets::unmount();dsp_bootstrap::release_after_audio_shutdown();gfxExit();return ok?0:1;}\n'
                            ' rom_setup_3ds::log_memory("loading-resources-released");')
        text = replace_once(text, '    return sm64ds_forge_main_result(result);',
                            '    if(sd_reads::requested())return ft_finish(result==0,"SM64DS whole member reads; see reads.csv")?0:1;\n'
                            '    return sm64ds_forge_main_result(result);')
    source = work / "game_entry.cpp"
    source.write_text(text)
    return source


def link(command, work, elf):
    command = command.copy()
    command[command.index("-o") + 1] = str(elf)
    # Short aliases keep collect2's expanded argv within Darwin ARG_MAX even
    # from /tmp. Every original input retains its order and resolves to itself.
    parents = {}
    for i, arg in enumerate(command):
        p = Path(arg)
        if p.is_absolute() and p.suffix in (".o", ".a"):
            if p.parent not in parents:
                alias = work / f"inputs-{len(parents)}"
                if not alias.exists():
                    alias.symlink_to(p.parent, target_is_directory=True)
                check(alias.resolve() == p.parent.resolve(), "Link alias differs")
                parents[p.parent] = alias.name
            command[i] = str(Path(parents[p.parent]) / p.name)
    run_link(command, work, elf.stem, check=True)


def build(number, work, restart, reads=False):
    seal = numbered.forge.HARDWARE.parent / f"build{number}"
    tour = f"SM64DS-BUILD{number}-Forge-Tour"
    name = tour.replace("-Tour", "-SD-Reads" if reads else "-SD-Journey-Restart" if restart else "-SD-Journey")
    receipt = json.loads((seal / (tour + ".json")).read_text())
    base_cia = numbered.DIST / (tour + ".cia")
    check(sha(base_cia) == receipt["sha256"] and sha(seal / (tour + ".elf")) == receipt["elf_sha256"],
          "Sealed Forge Tour mismatch")
    units = json.loads((seal / "forge-compile.json").read_text())
    command = json.loads((seal / "forge-link.json").read_text())
    check(command[command.index("-o") + 1] == str(seal / (tour + ".elf")), "Expected Forge Tour link")
    for u in units:
        check(command.count(u["object"]) == 1 and sha(Path(u["object"])) == u["object_sha256"],
              "Sealed object mismatch: " + u["object"])
    entry, = (u for u in units if Path(u["object"]).name == "forge-game_entry.o")
    cxx = Path(command[0])
    os.environ.update(DEVKITPRO=str(cxx.parents[2]), DEVKITARM=str(cxx.parents[1]))
    # First reproduce the entire sealed link. This covers all recovered objects and archives.
    baseline = work / (tour + ".elf")
    link(command, work, baseline)
    check(sha(baseline) == receipt["elf_sha256"], "Full-game Tour relink differs")

    args = entry["arguments"].copy()
    obj = work / "entry.o"
    deps = work / "entry.d"
    args[args.index("-o") + 1] = str(obj)
    if "-MF" in args:
        args[args.index("-MF") + 1] = str(deps)
    else:
        args[1:1] = ["-MMD", "-MF", str(deps)]
    # Also prove the numbered include tree still reproduces the sealed entry.
    run(*args)
    check(sha(obj) == entry["object_sha256"], "Original entry recipe or headers differ")
    source = stage_entry(seal, work, entry, restart, reads)
    args[args.index("-c") + 1] = str(source)
    # Capture the preprocessor's actual inputs, including the numbered cache implementation.
    args[1:1] = ["-iquote", str(seal), "-iquote", str(HEADER.parent),
                  "-fdebug-prefix-map=" + str(work) + "=forge-sd-journey"]
    run(*args)
    includes = set(shlex.split(deps.read_text().replace("\\\n", " ")))
    platform = seal / numbered.PLAT
    for header in [HEADER, source, seal / "rom_setup_3ds.hpp", platform / "packed_assets.hpp",
                   platform / "packed_assets_3ds.hpp", platform / "build_version.hpp"]:
        check({p for p in includes if p.endswith("/" + header.name)} == {str(header)}, str(header))
    if restart:
        cleanup_header = HEADER.with_name("forge_sd_result.hpp")
        check(str(cleanup_header) in includes, "Missing SD cleanup implementation")
        command.insert(1, "-Wl,--wrap=ft_finish")
    command[command.index(entry["object"])] = str(obj)
    elf = work / (name + ".elf")
    # The new entry lives in work, whereas other objects keep their original aliases.
    link(command, work / "candidate-link", elf)
    if number >= 150:
        numbered.check_cache_code(cxx.with_name("arm-none-eabi-objdump"), elf, number)

    banks = work / "tour"
    numbered.extract(base_cia, banks)
    image = banks / "image.romfs"
    owner = sha(banks / "banks/mario.sm64ds")
    check(sha(image) == receipt["romfs_sha256"] and owner == sha(ROOT / "local/mario.sm64ds"),
          "Tour RomFS or owner pack mismatch")
    clock = work / "clock.c"
    clock.write_text(f"""#include <time.h>
static time_t fixed(time_t *p) {{ if(p) *p={numbered.EPOCH}; return {numbered.EPOCH}; }}
__attribute__((used,section("__DATA,__interpose")))
static const struct {{ time_t (*n)(time_t*), (*o)(time_t*); }} entry={{fixed,time}};
""")
    dylib = work / "clock.dylib"
    run("cc", "-dynamiclib", clock, "-o", dylib)
    cia = work / (name + ".cia")
    run(numbered.MAKEROM, "-f", "cia", "-target", "t", "-exefslogo", "-ver", "3", "-elf", elf,
        "-rsf", seal / "forge.rsf", "-icon", banks / "exefs/icon.bin", "-banner", banks / "exefs/banner.bin",
        "-romfs", image, "-o", cia, cwd=work, env={**os.environ, "DYLD_INSERT_LIBRARIES": str(dylib)})
    ex, files, metadata = cia_parts(cia.read_bytes(), native_test=True, expected_title_id=TITLE)
    profile(ex, TITLE)
    matched = code_identity(files[".code"], ex, elf.read_bytes())
    checked = work / "checked"
    numbered.extract(cia, checked)
    code = (checked / "exefs/code.bin").read_bytes()
    check(sha(checked / "exefs/code.bin") == matched["expected_sha256"], "Extracted code mismatch")
    check(sha(checked / "image.romfs") == receipt["romfs_sha256"] and
          numbered.forge.manifest(checked / "banks") == numbered.forge.manifest(banks / "banks"), "RomFS mismatch")
    for member in ("icon", "banner"):
        check(files[member] == (banks / f"exefs/{member}.bin").read_bytes(), "Artwork mismatch")
    for marker in [f"BUILD {number}", "JOURNEY", "sdmc:/3ds/forge.test/active",
                   "sdmc:/3ds/forge.test/out/stage.txt", "sdmc:/3ds/forge.test/sm64ds-test.sav",
                   "romfs:/mario.sm64ds", "sdmc:/3ds/forge.test/sd-journey/owner.sm64ds",
                   "Forge JOURNEY source=%s shared_handle=active cached_members=%u\n"]:
        check(marker.encode() + b"\0" in code, "Missing executable marker: " + marker)
    for old in {148,149,150,151,152,153,154} - {number}:
        check(f"BUILD {old}\0".encode() not in code, "Mixed build labels")
    captured = OUT / (name + "-entry.cpp")
    evidence = dict(build=number, stage="JOURNEY 0 1 0", cia=str(OUT / cia.name), sha256=sha(cia),
                    elf=str(OUT / elf.name), elf_sha256=sha(elf), entry=str(captured), entry_sha256=sha(source),
                    overlay=str(HEADER), overlay_sha256=sha(HEADER), sealed_tour=receipt,
                    compile_recipe_sha256=sha(seal / "forge-compile.json"), link_recipe_sha256=sha(seal / "forge-link.json"),
                    packed_header_sha256=sha(platform / "packed_assets.hpp"), owner_pack_sha256=owner,
                    title_id=f"{TITLE:016X}", code=matched, **metadata, device_run=False)
    if restart:
        evidence["cleanup_header_sha256"] = sha(cleanup_header)
        check(b"SD pack cleanup or storage receipt failed after restart" in code, "Missing cleanup handoff")
    if reads:
        read_header = HEADER.with_name("forge_sd_reads.hpp")
        check(str(read_header) in includes and b"reads.csv" in code, "Missing SD read comparison")
        evidence.update(stage="READS 0 1 0", reads_header_sha256=sha(read_header))
    report = work / (name + ".json")
    report.write_text(json.dumps(evidence, indent=2) + "\n")
    overlay_copy = work / HEADER.name
    overlay_copy.write_bytes(HEADER.read_bytes())
    outputs = [(source, captured), (overlay_copy, OUT / HEADER.name), (elf, OUT / elf.name),
               (report, OUT / report.name), (cia, OUT / cia.name)]
    for src, dest in outputs:
        src.chmod(0o600)
        if dest.exists():
            check(sha(src) == sha(dest), "Existing fixture differs: " + str(dest))
    for src, dest in outputs:
        if not dest.exists():
            os.link(src, dest)
    print(f"{evidence['sha256']}  {OUT / cia.name}", flush=True)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("build", nargs="?", choices=(149, 150, 154), type=int)
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument("--reads", action="store_true", help="Compare SD request counts and timings before game startup")
    mode.add_argument("--restart-cleanup", action="store_true", help="Collect gameplay evidence, then clean the SD pack in a fresh process")
    options = cli.parse_args()
    selection = options.build
    for number in [selection] if selection else [150, 149]:
        with tempfile.TemporaryDirectory(prefix="sm64ds-sd-journey-") as temporary:
            work = Path(temporary).resolve()
            (work / "candidate-link").mkdir()
            build(number, work, options.restart_cleanup, options.reads)
