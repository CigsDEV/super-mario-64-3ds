#!/usr/bin/env python3
"""Relink numbered gameplay candidates from the recovered BUILD148 objects."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import tempfile

import build_forge_gameplay as forge
from compiler_link import run_link
from prepare_integrated_native_renderer import fixed_cadence_patch, cadence_stall_patch, native_background_compose, candidate_change_patch, native_map_tone_patch, native_map_objects_patch
from verify_integrated_cia import elf_image, profile, verify
from prepare_integrated_movement import enhance_runtime_patch
from prepare_integrated_render60 import KUPPA_PROCESSOR, KUPPA_PROCESSOR_SKIP

ROOT = forge.ROOT
PLAT = Path("port/platform/3ds")
PRODUCTION = ROOT / "source/integrated_native"
LINK = forge.BUILD / "menu-compile/native-test-game-main-link-command.json"
DIST = ROOT / "dist"
HARDWARE_CIA = forge.HARDWARE / "SM64DS-Native-BUILD148.cia"
FORGE_BASELINE = ROOT / "build/forge-gameplay/SM64DS-BUILD148-Forge-Submitted.cia"
FORGE_BASELINE_SHA = "4c2fbab214d7c6313128f56a92c5f6dbfa64ffcae4dba1a738a7e0b46743ca13"
MAKEROM = ROOT.parent / "MARIO KART 64/Tools/bin/makerom"
CTRTOOL = os.getenv("CTRTOOL") or shutil.which("ctrtool") or Path.home() / "dkp-work/src-tools/Project_CTR/ctrtool/bin/ctrtool"
EPOCH = 1795812617  # Same makerom metadata seed as the recovered beta-02 release.
VERIFY_SYMBOL = "_ZN13packed_assets6verifyEPKcPFbRKN13rom_bootstrap8ProgressEPvES6_"
# BUILD162: a code-only CIA. Companion data and the 542 native banks come from
# the owner's sdmc:/3ds/sm64ds/data.sm64ds (SM64DSP2, mounted as s64:); RomFS is
# absent. These production headers replace the recovered BUILD148 setup chain.
DATA_PACKAGE_BUILD = 162
CACHE_SYMBOL = "_ZN13packed_assets12cache_memberEPKcj"
# BUILD163: data.sm64ds SM64DSP3 adds the level preload section and the RAM
# residency behind s64: (packed_preload.hpp); SM64DSP2 packages are refused.
DATA_PACKAGE_HEADERS = ("rom_setup_3ds.hpp", "packed_assets_3ds.hpp", "packed_assets.hpp",
                        "packed_native.hpp", "packed_preload.hpp", "native_bank_set.hpp", "loading_locale.hpp")


# BUILD164: the render worker's and the model capture's translation units
# (never game code) at -O3. GCC keeps IEEE semantics at -O3 (no
# reassociation, and the ARM11's VFPv2 has no fused multiply-add to
# contract into), so values are unchanged; -fno-math-errno only lets sqrtf
# skip the errno call path (same result). No -ffast-math: the validators use
# std::isfinite, which -ffinite-math-only folds to true, and the skinning
# relies on its exact operation order (scene_producer.cpp).
OPT_BUILD = 164
OPT_FLAGS = ("-O3", "-fno-math-errno")
OPT_CAPTURE_UNITS = {  # recompiled from these sources from BUILD164 on
    "scene_producer": "source/integrated_native/renderer", "game_materials": "source/integrated_native/renderer",
    "game_lighting": "source/integrated_native/renderer", "game_model_pose": "source/native_renderer",
    "model_instance": "source/native_renderer", "scene_frame": "source/native_renderer",
    "game_material": "source/native_renderer", "citro3d_backend": "source/native_renderer",
}
OPT_UNITS = ("scene_renderer", "native_batch", "native_model", "contracts", *OPT_CAPTURE_UNITS)

# BUILD167: the opening skip fades to black and tears the opening down at the
# top of the script processor (intro_skip.cpp, port/unmatched/player_script.cpp),
# and the "Press START to skip" hint fades in through the channel opacity
# (enhance_runtime). These option units come from the repository from here on;
# the checkout's copies are the BUILD148 ones (enhance_runtime.cpp plus the
# movement preparer's input seam, re-applied here).
INTRO_SKIP_BUILD = 167
INTRO_SKIP_HEADERS = ("enhance_runtime.h", "intro_skip.hpp")

# BUILD168: the stereo screen plane follows the camera-to-target distance,
# reported by the view install in game_graphics_guard.cpp (repository copy).
STEREO_BUILD = 168

# BUILD173: the owner's "Super Mario 64 3DS" logo replaces the title logo; the
# boot loading screen draws the same logo. BUILD173 rewrote the overlay's logo
# tiles, which broke the CRC gate of the native menu canvases (black top screen).
# From BUILD174 the overlay stays original and title_logo.cpp supplies the
# picture that scene_renderer.cpp writes into the title's logo canvas (5206).
TITLE_LOGO_BUILD = 173
CANVAS_LOGO_BUILD = 174

# BUILD175: in 3D the shadow volumes take the scene's stereo shift (their bare
# projection matrix was read as the skybox and put at infinity in each eye);
# citro3d_backend.cpp, a repository unit from OPT_BUILD on. No gate needed.
# BUILD176: New 3DS 60 FPS pairs with the 3D on: the GPU starts at each image's
# first cleared pass and the exact image follows the interpolated one on the
# worker (citro3d_backend.cpp, scene_renderer.cpp, game_runtime.cpp: repository
# units). No gate needed.
# BUILD178: a missed chained pair holds 2 updates at one image instead of 8
# (game_runtime.cpp, repository unit). No gate needed.
# BUILD179: per-pass GPU clock (P3D completion events per command list) and
# the 60 FPS pacing reasons, printed only with SM64DS_GPU_PASSES=1, which the
# Forge-AutoFPS entry sets from this build on (citro3d_backend.cpp,
# scene_renderer.cpp, game_runtime.cpp: repository units). No gate needed.
# BUILD180: render-target clears limited to the drawn rows (3D: 400 of 1024)
# and a constant 2-update hold after a missed chained pair (citro3d_backend.cpp,
# game_runtime.cpp: repository units). No gate needed.
# BUILD181: the partial clear engages (240-wide area on the 256-wide surface),
# a 60 FPS pair's second image draws the lower-LCD map, and front-plane text
# lying on back-plane content (Peach's letter) shares its stereo depth
# (citro3d_backend.cpp, scene_renderer.cpp, game_runtime.cpp). No gate needed.
# BUILD182: the opening's waiting brothers far from the camera are not drawn
# (intro_skip.cpp, scene_producer, game_runtime.cpp) and an unchanged lower-LCD
# canvas was meant to stay on the LCD (screen_compositor.cpp, scene_renderer.cpp).
# BUILD182 did NOT recompile screen_compositor.cpp: the frozen object kept the
# old ScreenCompositor layout and the kept canvas never engaged. Do not ship it.
# BUILD183: screen_compositor.cpp is a repository unit from here on.
COMPOSITOR_BUILD = 183
# BUILD183 on the New 3DS kept no lower canvas (keptLower=0): the lower plane
# is uploaded again on most updates with the same pixels. BUILD184: only an
# upload whose 8-row band comparison finds a change renews the description.
# BUILD184 still kept nothing: the intro and gameplay lower LCD is the GPU map
# (other_affine), excluded from the key. BUILD185 keys it by map passes drawn.
TITLE_LOGO_FILES = ("title_logo.hpp", "title_logo_3ds.hpp", "title_logo.cpp")


def check(condition, message):
    if not condition:
        raise ValueError(message)


def check_cache_code(objdump, binary, number=150):
    # In the recovered toolchain cache_member is inlined in packed_assets::verify.
    asm = forge.run(objdump, "-d", "--disassemble=" + VERIFY_SYMBOL, binary,
                    capture_output=True, text=True).stdout
    # BUILD154 branches away for sizes above 512. Verify the extra retained
    # names in the same ARM binary in addition to the inclusive boundary.
    branch = "bls" if number < 154 else "(?:bhi|bls)"
    if number >= DATA_PACKAGE_BUILD:
        # The v2 verify outgrew inlining: the unchanged policy may sit in an
        # out-of-line cache_member, whose 512 test ends in a conditional move.
        asm += forge.run(objdump, "-d", "--disassemble=" + CACHE_SYMBOL, binary,
                         capture_output=True, text=True).stdout
        branch = r"(?:b|mov)(?:hi|ls)"
    if number >= 154:
        data = Path(binary).read_bytes()
        for member in ("player/Y_op_sit_to_stand.bca", "normal_obj/obj_cannon/houdai.bmd"):
            check(member.encode() + b"\0" in data, f"Missing retained file {member} in {binary}")
    check(re.search(r"\bcmp\s+r\d+, #512\b[^\n]*\n[^\n]*\b" + branch + r"\b", asm),
          f"Missing inclusive 512-byte retention branch in {binary}")


def check_writable_symbol(readelf, elf, symbol):
    """The symbol must lie in an allocated, writable section of the linked ELF."""
    sections = forge.run(readelf, "-SW", elf, capture_output=True, text=True).stdout
    symbols = forge.run(readelf, "-sW", elf, capture_output=True, text=True).stdout
    address, = [int(line.split()[1], 16) for line in symbols.splitlines()
                if line.split()[-1:] == [symbol]]
    for line in sections.splitlines():
        m = re.match(r"\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+([0-9a-f]{8})\s+[0-9a-f]+\s+([0-9a-f]+)\s+\S+\s+(\S*)", line)
        if m and int(m[2], 16) <= address < int(m[2], 16) + int(m[3], 16) and int(m[2], 16):
            check("W" in m[4] and "A" in m[4], f"{symbol} is in read-only {m[1]}")
            return
    raise ValueError(f"{symbol} is not in any allocated section")


def stage(out, number):
    platform = out / PLAT
    # Mirror the platform header search tree, including relative includes.
    # Large unrelated source/object trees are read only through their original paths.
    platform.mkdir(parents=True, exist_ok=True)
    for path in (forge.BASE / "port").iterdir():
        dest = out / "port" / path.name
        if not dest.exists():
            dest.symlink_to(path)
    for path in forge.PLATFORM.rglob("*"):
        if path.is_file() and path.suffix in (".h", ".hpp", ".inc", ".inl"):
            dest = platform / path.relative_to(forge.PLATFORM)
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, dest)
    # The project counter may advance after this build number has been reserved.
    version = platform / "build_version.hpp"
    version.write_text(forge.replace_once(version.read_text(), "#define SM64DS_BUILD_NUMBER 148\n",
                                          f"#define SM64DS_BUILD_NUMBER {number}\n"))
    shutil.copyfile(PRODUCTION / "packed_assets.hpp", platform / "packed_assets.hpp")
    if number >= DATA_PACKAGE_BUILD:
        for header in DATA_PACKAGE_HEADERS:
            shutil.copyfile(PRODUCTION / header, platform / header)
    if number >= INTRO_SKIP_BUILD:
        for header in INTRO_SKIP_HEADERS:
            shutil.copyfile(PRODUCTION / "options" / header, platform / header)
    if number >= TITLE_LOGO_BUILD:
        for name in TITLE_LOGO_FILES:
            shutil.copyfile(PRODUCTION / name, platform / name)
    if number >= COMPOSITOR_BUILD:
        # The dump progress screen paints the lower LCD and tells the compositor.
        shutil.copyfile(PRODUCTION / "options/dump_screen.hpp", platform / "dump_screen.hpp")
    native = platform / "native_renderer"
    for directory in (ROOT / "source/native_renderer", PRODUCTION / "renderer"):
        for header in directory.iterdir():
            if header.suffix in (".h", ".hpp"):
                shutil.copyfile(header, native / header.name)
    for unit in ("game_runtime.cpp", "hang_watchdog.cpp"):
        shutil.copyfile(PRODUCTION / "renderer" / unit, native / unit)

    # Supply the native generator with the recovered Render60 VBlank policy.
    vendor = ROOT / "third_party/sm64ds-3ds" / PLAT
    frozen = (forge.PLATFORM / "observed_cadence.cpp").read_text()
    begin = frozen.index("    // Render60: standard Citro3D")
    end = frozen.index("    else unsetenv", begin)
    before = forge.replace_once((vendor / "observed_cadence.cpp").read_text(),
                                '    if(enabled)setenv("PLAYER_RESIDENT_NO_VBLANK_WAIT","1",1);\n',
                                frozen[begin:end])
    clock, cadence = fixed_cadence_patch((vendor / "observed_cycle_clock.h").read_text(), before)
    check(clock == (platform / "observed_cycle_clock.h").read_text(), "Recovered clock header differs")
    (platform / "observed_cadence.cpp").write_text(cadence_stall_patch(cadence))


def compile_and_link(out, is_forge, name, number):
    platform = out / PLAT
    command = json.loads(LINK.read_text())
    cxx = Path(command[0])
    os.environ.update(DEVKITPRO=str(cxx.parents[2]), DEVKITARM=str(cxx.parents[1]))
    os.environ["PATH"] = str(cxx.parent) + os.pathsep + os.environ["PATH"]
    stage(out, number)
    make = (forge.TARGET / "build.make").read_text().splitlines()
    native = platform / "native_renderer"
    mode = "forge" if is_forge else "manual"
    units = []

    def add(src, original, extra=(), custom=True, c=False):
        args = forge.flags("C" if c else "CXX")
        if custom:
            recipe, = [s for s in make if " -MD " in s and s.endswith("/" + original + '.cpp"')]
            tokens = shlex.split(recipe)
            args = tokens[tokens.index("$(CXX_DEFINES)") + 1:tokens.index("$(CXX_INCLUDES)")] + args
        args = [a.replace(str(forge.BASE / "port"), str(out / "port")) for a in args]
        if number >= 152:
            args.insert(0, "-I" + str(out / "include"))
        dest = out / (mode + "-" + original + ".o")
        units.append((original, dest, [cxx.with_name("arm-none-eabi-gcc") if c else cxx,
                                      *args, *extra, "-I" + str(forge.DEVICE), "-c", src, "-o", dest]))

    # Recompile all other platform consumers of the inline build label.
    for unit in ("enhance_overlay", "enhance_runtime", "native_pause_menu", "player_present", "viewer_3ds"):
        src = platform / (unit + ".cpp")
        if unit == "enhance_runtime" and number >= INTRO_SKIP_BUILD:
            src.write_text(enhance_runtime_patch((PRODUCTION / "options" / src.name).read_text()))
        else:
            shutil.copyfile(forge.PLATFORM / src.name, src)
        add(src, unit)
    if number >= INTRO_SKIP_BUILD:
        src = platform / "intro_skip.cpp"
        shutil.copyfile(PRODUCTION / "options" / src.name, src)
        add(src, "intro_skip")
        # out/port/unmatched links to the checkout: stage the patched copy
        # beside the other generated units (its headers come from -I paths).
        src = out / "player_script.cpp"
        src.write_text(forge.replace_once((forge.BASE / "port/unmatched" / src.name).read_text(),
                                          KUPPA_PROCESSOR, KUPPA_PROCESSOR_SKIP))
        add(src, "player_script")
    add(platform / "observed_cadence.cpp", "observed_cadence")
    add(native / "hang_watchdog.cpp", "hang_watchdog")
    add(native / "game_runtime.cpp", "game_runtime", ["-DSM64DS_FORGE_TEST=1"] if is_forge else [])
    if number >= 152:
        original = forge.BASE / "port/ntr"
        ppu, header = native_background_compose((original / "ppu.cpp").read_text(),
                                                (original / "include/ntr/ppu.h").read_text())
        if number >= 156:
            signature = "void ppu_native_affine_clone("
            def clone_body(text):
                begin = text.index(signature)
                return text[begin:text.index("\n}", begin) + 2]
            authored = (ROOT / "tools/native_renderer/ppu_affine_front.inc").read_text()
            ppu = forge.replace_once(ppu, clone_body(ppu), clone_body(authored))
        if number >= 160:
            ppu, header = candidate_change_patch(ppu, header)
        if number >= 163:
            ppu, header = native_map_tone_patch(ppu, header)
        if number >= 164:
            ppu, header = native_map_objects_patch(ppu, header)
        dest_header = out / "include/ntr/ppu.h"
        dest_header.parent.mkdir(parents=True, exist_ok=True)
        dest_header.write_text(header)
        src = out / "ppu.cpp"
        src.write_text(ppu)
        flags = (forge.BUILD / "cmake/CMakeFiles/ntr.dir/flags.make").read_text()
        args = ["-I" + str(out / "include")]
        for key in ("DEFINES", "INCLUDES", "FLAGS"):
            args.extend(a.replace(str(forge.BASE / "port"), str(out / "port"))
                        for a in shlex.split(re.search(rf"^CXX_{key} = (.*)$", flags, re.M)[1]))
        obj = out / (mode + "-ppu.o")
        units.append(("ppu", obj, [cxx, *args, "-c", src, "-o", obj]))
    if number >= 151:
        for unit in ("model_bank", "image_bank", "menu_oam_hooks", "menu_backgrounds"):
            source = (PRODUCTION / "renderer" if unit.startswith("menu_") else ROOT / "source/native_renderer")
            staged = native / (unit + ".cpp")
            shutil.copyfile(source / staged.name, staged)
            add(staged, unit)
    if number >= 155:
        for unit in ("contracts", "native_model"):
            staged = native / (unit + ".cpp")
            shutil.copyfile(ROOT / "source/native_renderer" / staged.name, staged)
            add(staged, unit)
    if number >= 157:
        staged = native / "native_batch.cpp"
        shutil.copyfile(ROOT / "source/native_renderer" / staged.name, staged)
        add(staged, "native_batch")
    if number >= 159:
        staged = native / "scene_renderer.cpp"
        shutil.copyfile(ROOT / "source/native_renderer" / staged.name, staged)
        add(staged, "scene_renderer")
    if number >= COMPOSITOR_BUILD:
        staged = native / "screen_compositor.cpp"
        shutil.copyfile(ROOT / "source/native_renderer" / staged.name, staged)
        add(staged, "screen_compositor")
        culling = platform / "display_culling.cpp"
        shutil.copyfile(PRODUCTION / "options" / culling.name, culling)
        add(culling, "display_culling")
        staged = native / "menu_sprite_hooks.cpp"
        shutil.copyfile(PRODUCTION / "renderer" / staged.name, staged)
        add(staged, "menu_sprite_hooks")
        # The file selector's label routine gets its button transform natively.
        command[1:1] = ["-Wl,--wrap=func_ov007_020b413c"]
    if number >= STEREO_BUILD:
        staged = native / "game_graphics_guard.cpp"
        shutil.copyfile(PRODUCTION / "renderer" / staged.name, staged)
        add(staged, "game_graphics_guard")
    if number >= OPT_BUILD:
        for unit, directory in OPT_CAPTURE_UNITS.items():
            staged = native / (unit + ".cpp")
            shutil.copyfile(ROOT / directory / staged.name, staged)
            add(staged, unit)
    data_package = number >= DATA_PACKAGE_BUILD
    if is_forge:
        forge.OUT = out
        entry = forge.isolated_entry(platform / "rom_setup_3ds.hpp" if data_package else None)
        tests = ROOT / "tests/native_renderer"
        capture = out / "forge_gameplay.cpp"
        if not (out / (name + ".elf")).exists():
            shutil.copyfile(tests / capture.name, capture)
        # A sealed Tour rebuild replays the harness snapshot it was built with.
        shutil.copyfile(tests / "forge_phases.hpp", out / "forge_phases.hpp")
        add(capture, "test_mode", ["-DSM64DS_FORGE_TEST=1"])
        add(forge.DEVICE / "port.c", "port", custom=False, c=True)
    else:
        entry = platform / "game_entry.cpp"
        shutil.copyfile(forge.PLATFORM / entry.name, entry)
        if data_package:
            entry.write_text(forge.data_package_entry(entry.read_text()))
        add(forge.RENDERER / "test_mode.cpp", "test_mode", ["-DSM64DS_PUBLIC_BETA=1"])
    # Before BUILD162 both used the beta-02 entry that mounts the installed
    # RomFS bank set; from BUILD162 both mount data.sm64ds from the SD.
    deps = out / f"{mode}-game_entry.d"
    title_logo = number >= TITLE_LOGO_BUILD
    if title_logo:
        check(number >= CANVAS_LOGO_BUILD, "BUILD173 is sealed: its overlay-tile logo was replaced by the canvas picture")
        add(platform / "title_logo.cpp", "title_logo", custom=False)
    add(entry, "game_entry", ["-DSM64DS_NATIVE_TEST_BUILD=1", *(["-DSM64DS_TITLE_LOGO=1"] if title_logo else []),
                              "-MMD", "-MF", deps], custom=False)
    if number >= OPT_BUILD:
        for unit, _, argv in units:
            if unit in OPT_UNITS:
                at = argv.index("-c")
                argv[at:at] = list(OPT_FLAGS)
        check({unit for unit, _, _ in units} >= set(OPT_UNITS), "Missing an optimised renderer/capture unit")
    with ThreadPoolExecutor(max_workers=6) as pool:
        list(pool.map(lambda unit: forge.run(*unit[2]), units))
    dependencies = set(shlex.split(deps.read_text().replace("\\\n", " ")))
    headers = [entry.parent / "rom_setup_3ds.hpp", platform / "packed_assets_3ds.hpp",
               platform / "packed_assets.hpp", platform / "build_version.hpp"]
    if data_package:
        headers += [platform / name for name in ("packed_native.hpp", "packed_preload.hpp", "native_bank_set.hpp",
                                                 "loading_locale.hpp")]
    if title_logo:
        headers.append(platform / "title_logo.hpp")
    for header in headers:
        matches = {path for path in dependencies if path.endswith("/" + header.name)}
        check(matches == {str(header)}, f"{mode} entry used unexpected {header.name}: {matches}")
    check(not any(path.endswith("/packed_builder.hpp") for path in dependencies) or not data_package,
          f"{mode} entry still includes the on-console ROM builder")
    for header in (DATA_PACKAGE_HEADERS if data_package else ("packed_assets.hpp",)):
        compiled = entry.parent / header if header == "rom_setup_3ds.hpp" else platform / header
        check(forge.sha(compiled) == forge.sha(PRODUCTION / header), f"Compiled {header} differs from production")
    objdump = cxx.with_name("arm-none-eabi-objdump")
    check_cache_code(objdump, out / f"{mode}-game_entry.o", number)
    for unit, dest, _ in units:
        if unit == "port":
            command[1:1] = [str(dest), *["-Wl,--wrap=" + symbol for symbol in
                            (forge.LOAD, forge.SAVE, "FSUSER_OpenFile", "FSUSER_CreateDirectory")]]
        elif unit == "ppu":
            archive = str(forge.BUILD / "cmake/libntr.a")
            command.insert(command.index(archive), str(dest))
        elif unit == "title_logo":
            command[1:1] = [str(dest)]
        else:
            i, = [i for i, arg in enumerate(command) if arg.endswith("/" + unit + ".o")]
            command[i] = str(dest)
    if number >= 160:
        # Issue #6 (Dire, Dire Docks): TextureTransformer::Prepare stores a
        # resolved material index into ov002's static texture-animation table
        # (data_ov002_02100364). On the DS overlays live in writable RAM; the
        # generated table sat in .rodata and the write faulted (data abort,
        # permission). Same bytes, writable section.
        i, = [i for i, arg in enumerate(command) if arg.endswith("/player_rodata.o")]
        writable = out / (mode + "-player_rodata.o")
        forge.run(cxx.with_name("arm-none-eabi-objcopy"),
                  "--rename-section", ".rodata.sm64ds_ov002=.data.sm64ds_ov002,alloc,load,contents,data",
                  command[i], writable)
        command[i] = str(writable)
    elf = out / (name + ".elf")
    command[command.index("-o") + 1] = str(elf)
    if elf.exists():
        with tempfile.TemporaryDirectory(prefix="sm64ds-relink-") as temp:
            rebuilt = Path(temp) / elf.name
            compare = command.copy()
            compare[compare.index("-o") + 1] = str(rebuilt)
            run_link(compare, out, name, check=True)
            check(forge.sha(rebuilt) == forge.sha(elf), f"Rebuild differs from numbered ELF {elf}")
    else:
        run_link(command, out, name, check=True)
    check_cache_code(objdump, elf, number)
    if number >= 160:
        check_writable_symbol(cxx.with_name("arm-none-eabi-readelf"), elf, "data_ov002_02100364")
    (out / (mode + "-link.json")).write_text(json.dumps(command, indent=2) + "\n")
    compile_inputs = [dict(source=str(argv[-3]), sha256=forge.sha(argv[-3]), object=str(obj),
                           object_sha256=forge.sha(obj), arguments=[str(arg) for arg in argv])
                      for _, obj, argv in units]
    (out / (mode + "-compile.json")).write_text(json.dumps(compile_inputs, indent=2) + "\n")
    return elf


# BUILD164 Forge-Profile: the sealed Tour entry, plus the game thread's
# producer/capture clocks (game_runtime: SM64DS_FRESH_NATIVE_PROFILE=1).
PROFILE_ENTRY_ANCHOR = 'setenv("SM64DS_FPS_LOCK","1",1))return 1;'
PROFILE_ENTRY_SETENV = '\n if(setenv("SM64DS_FRESH_NATIVE_PROFILE","1",1))return 1;'
# BUILD168 Forge-AutoFPS: the sealed Tour with the shipping frame-rate default
# (display.fps_lock=auto: Old 3DS 30, New 3DS 60) instead of the Tour's forced
# 30, so a New 3DS journey measures 60 FPS (stereo included). Entry only.
AUTO_FPS_BUILD = 168
AUTO_FPS_ENTRY_LOCK = ('setenv("SM64DS_SETTINGS","display.fps_lock=30;input.mode=0",1) ||\n'
                       '    setenv("SM64DS_FPS_LOCK","1",1))return 1;')
AUTO_FPS_ENTRY_AUTO = 'setenv("SM64DS_SETTINGS","display.fps_lock=auto;input.mode=0",1))return 1;'
# BUILD177 Forge-AutoFPS: the frame counter on screen (debug.show_fps=1, images
# shown per second), so the owner watches the frame rate live during a run.
AUTO_FPS_SHOW_BUILD = 177
AUTO_FPS_ENTRY_SHOW = 'setenv("SM64DS_SETTINGS","display.fps_lock=auto;input.mode=0;debug.show_fps=1",1))return 1;'
# BUILD179 Forge-AutoFPS: also the per-pass GPU clock and pacing reasons in the log.
AUTO_FPS_PASSES_BUILD = 179
AUTO_FPS_ENTRY_PASSES = ('setenv("SM64DS_SETTINGS","display.fps_lock=auto;input.mode=0;debug.show_fps=1",1) ||\n'
                         '    setenv("SM64DS_GPU_PASSES","1",1))return 1;')
# BUILD166 Forge-Profile: per-actor-class clocks of the DS game update
# (tests/native_renderer/forge_actor_profile*.{hpp,cpp}): link-time wraps of
# the main loop's phases, the four fBase_c::Process dispatchers and the
# collision/particle entry points, plus actors-NN.csv from the harness
# (forge_gameplay.cpp SM64DS_FORGE_ACTOR_PROFILE). Tour and Manual never link it.
ACTOR_PROFILE_BUILD = 166
ACTOR_PROFILE_SOURCES = ("forge_actor_profile.hpp", "forge_actor_profile_3ds.cpp")
ACTOR_PROFILE_WRAPS = (
    "func_02019ac4", "func_0203bb60", "func_0203bc7c", "func_02023498", "func_02044120", "func_020441cc",
    "func_02019404", "func_0201a4bc", "func_0201ffcc", "func_020132d8",
    "func_0204335c", "func_02043288", "func_0204322c", "func_020432e4",
    "_ZN9dBgCh_Gnd10DetectClsnEv", "_ZN9dBgCh_Lin10DetectClsnEv", "_ZN12dBgCh_SphCrr10DetectClsnEv",
    "_ZN8Particle10SysTracker6UpdateEv", "_ZN8Particle9RenderAllEv")


def link_tour_driver(out, name, tmp, single_visit=False, interior=False, base_cost=False, display=False, prepare=False, uploads=False,
                     profile=False, auto_fps=False):
    """Derive private captures from the objects of a sealed tour."""
    actor_profile = profile and int(out.name.removeprefix("build")) >= ACTOR_PROFILE_BUILD
    units = json.loads((out / "forge-compile.json").read_text())
    for unit in units:
        check(forge.sha(Path(unit["object"])) == unit["object_sha256"], "Staged Forge object changed")
    harness, = [unit for unit in units if Path(unit["object"]).name == "forge-test_mode.o"]
    map_profile = prepare and int(out.name.removeprefix("build")) >= 157
    if interior:
        tests = ROOT / "tests/native_renderer"
        source = Path(harness["source"]).read_text()
        source = forge.replace_once(source, "namespace {\ntour::Runner", '#include "forge_interior.hpp"\nnamespace {\ntour::Runner')
        if int(out.name.removeprefix("build")) >= 156:
            # A fresh run can start at the first unmeasured action. Only
            # reports produced in this visit count towards the requested range.
            begin = source.index("bool read_case(){")
            end = source.index("tour::Observation observe(){", begin)
            source = source[:begin] + '''interior::ActionRange requested;
bool read_case(){
    FILE* f=std::fopen(FT_OUTPUT "/stage.txt","rb");
    if(!f)return false;
    char mode[12]{},extra;
    int point=-1,layer=-1;
    const int n=std::fscanf(f,"%11s%d%d%d %c",mode,&first,&point,&layer,&extra);
    std::fclose(f);
    if(n!=4 || layer!=0)return false;
    const bool tail=!std::strcmp(mode,"ITAIL");
    if(!tail && (std::strcmp(mode,"INTERIOR") || point!=1))return false;
    if(!requested.select(first,1,tail?point:0))return false;
    current=first;
    resume.step=requested.first_step;
    return true;
}
''' + source[end:]
            source = forge.replace_once(source, 'observed_mask!=((1u<<limit())-1)', 'observed_mask!=requested.required()')
            source = forge.replace_once(source, 'for(unsigned i=0;i<limit();++i)', 'for(unsigned i=requested.first_step;i<limit();++i)')
        else:
            source = forge.replace_once(source, '    journey_run=!', '''    if(n!=4 || std::strcmp(mode,"INTERIOR") ||
        (first!=19 && first!=25) || levels!=1 || steps!=0)return false;
    std::strcpy(mode,"SM64DS");
    journey_run=!''')
        source = forge.replace_once(source, "runner.start(tour::tour_spot(current)", "runner.start(interior::home(current)")
        source = forge.replace_once(source, "reenter=next_step<limit() && resume.reentries<tour::kMaxReentries;", "reenter=false;")
        source = forge.replace_once(source, "runner.teleport_result(s.position && sm64ds_test_game_teleport(o.scene,s.area,s.x,s.y,s.z,s.angle));",
            'const bool ok=interior::place(s,o);runner.teleport_result(ok);if(!ok)stop("interior floor or area mismatch");')
        src = out / "forge_interior.cpp"
        src.write_text(source)
        args = harness["arguments"].copy()
        args.insert(1, "-I" + str(tests))
        obj = out / "forge-interior-test_mode.o"
        args[args.index("-c") + 1] = str(src)
        args[args.index("-o") + 1] = str(obj)
        forge.run(*args)
    elif profile:
        # The sealed Tour's own harness snapshot, compiled with its BUILD164
        # update/render split columns (forge_phases.hpp SM64DS_FORGE_PROFILE).
        check(forge.sha(Path(harness["source"])) == harness["sha256"], "Sealed Tour harness changed")
        check("SM64DS_FORGE_PROFILE" in (out / "forge_phases.hpp").read_text(), "Sealed Tour harness lacks the profile columns")
        args = harness["arguments"].copy()
        args.insert(1, "-DSM64DS_FORGE_PROFILE=1")
        if actor_profile:
            check("SM64DS_FORGE_ACTOR_PROFILE" in Path(harness["source"]).read_text(),
                  "Sealed Tour harness lacks the actor profile hooks")
            args.insert(1, "-DSM64DS_FORGE_ACTOR_PROFILE=1")
        obj = out / "forge-profile-test_mode.o"
        args[args.index("-o") + 1] = str(obj)
        forge.run(*args)
        if actor_profile:
            # Snapshot beside the sealed Tour on the first Forge-Profile link;
            # a sealed Forge-Profile relinks from its snapshot only.
            for source in ACTOR_PROFILE_SOURCES:
                staged = out / source
                if not (out / (name + ".elf")).exists():
                    shutil.copyfile(ROOT / "tests/native_renderer" / source, staged)
                check(staged.is_file(), f"Sealed {name} lacks its {source} snapshot")
            actor_args = harness["arguments"].copy()
            actor_args[1:1] = ["-DSM64DS_FORGE_PROFILE=1", "-DSM64DS_FORGE_ACTOR_PROFILE=1"]
            actor_obj = out / "forge-profile-actor_profile.o"
            actor_args[actor_args.index("-c") + 1] = str(out / "forge_actor_profile_3ds.cpp")
            actor_args[actor_args.index("-o") + 1] = str(actor_obj)
            forge.run(*actor_args)
    elif auto_fps:
        obj = Path(harness["object"])  # the sealed harness, unchanged
    elif single_visit or base_cost or display or prepare or uploads:
        baseline = out.parent / "build150/forge-compile.json"
        driver, = [u for u in json.loads(baseline.read_text()) if Path(u["object"]).name == "forge-test_mode.o"]
        obj = Path(driver["object"])
        check(forge.sha(obj) == driver["object_sha256"], "Single-visit test driver changed")
        if base_cost or display or prepare or uploads:
            if uploads:
                probe, header, suffix = "uploads", "forge_uploads.hpp", "uploads"
            elif prepare:
                probe, header, suffix = "prepare_capture", "forge_prepare.hpp", "prepare"
            elif display:
                probe, header, suffix = "display_capture", "forge_display.hpp", "display"
            else:
                probe, header, suffix = "base_cost", "forge_ppu_cost.hpp", "base-cost"
            sealed = Path(driver["source"])
            check(forge.sha(sealed) == driver["sha256"], "Single-visit source changed")
            # Predeclare the writer, then define it beside the original driver
            # so sampling can read the active action window without a new hook.
            contents = forge.replace_once(sealed.read_text(),
                'extern "C" int sm64ds_forge_main_result(int game_result){',
                f'namespace {probe} {{bool save();}}\nextern "C" int sm64ds_forge_main_result(int game_result){{\n'
                f'    if(!{probe}::save())game_result=1;')
            src = out / f"forge_{probe}.cpp"
            src.write_text(contents+f'\n#include "{header}"\n')
            obj = out / f"forge-{suffix}-test_mode.o"
            args = harness["arguments"].copy()
            args[1:1] = ["-I" + str(ROOT / "tests/native_renderer")]
            if map_profile:
                args.insert(1, "-DSM64DS_FORGE_MAP_PROFILE")
            args[args.index("-c") + 1] = str(src)
            args[args.index("-o") + 1] = str(obj)
            forge.run(*args)
    else:
        args = harness["arguments"].copy()
        obj = out / "forge-reentry-test_mode.o"
        args[args.index("-c") + 1] = str(ROOT / "tests/native_renderer/forge_gameplay.cpp")
        args[args.index("-o") + 1] = str(obj)
        forge.run(*args)
    command = json.loads((out / "forge-link.json").read_text())
    command[command.index(harness["object"])] = str(obj)
    if profile or auto_fps:
        entry, = [unit for unit in units if Path(unit["object"]).name == "forge-game_entry.o"]
        original = Path(entry["source"])
        check(forge.sha(original) == entry["sha256"], "Sealed Tour entry changed")
        # Beside the sealed entry: its staged rom_setup_3ds.hpp is included by a relative path.
        if auto_fps:
            src = out / "forge_auto_fps_entry.cpp"
            number = int(out.name.removeprefix("build"))
            entry_text = (AUTO_FPS_ENTRY_PASSES if number >= AUTO_FPS_PASSES_BUILD else
                          AUTO_FPS_ENTRY_SHOW if number >= AUTO_FPS_SHOW_BUILD else AUTO_FPS_ENTRY_AUTO)
            src.write_text(forge.replace_once(original.read_text(), AUTO_FPS_ENTRY_LOCK, entry_text))
        else:
            src = out / "forge_profile_entry.cpp"
            src.write_text(forge.replace_once(original.read_text(), PROFILE_ENTRY_ANCHOR, PROFILE_ENTRY_ANCHOR + PROFILE_ENTRY_SETENV))
        args = entry["arguments"].copy()
        if "-MMD" in args:  # never rewrite the sealed entry's dependency file
            at = args.index("-MMD")
            del args[at:at + 3]
        entry_obj = out / ("forge-auto-fps-game_entry.o" if auto_fps else "forge-profile-game_entry.o")
        args[args.index("-c") + 1] = str(src)
        args[args.index("-o") + 1] = str(entry_obj)
        forge.run(*args)
        command[command.index(entry["object"])] = str(entry_obj)
    if actor_profile:
        taken = [s for s in ACTOR_PROFILE_WRAPS if "-Wl,--wrap=" + s in command]
        check(not taken, f"Actor profile wraps already owned by the sealed link: {taken}")
        command[1:1] = [str(actor_obj), *("-Wl,--wrap=" + s for s in ACTOR_PROFILE_WRAPS)]
    if prepare:
        runtime, = [unit for unit in units if Path(unit["object"]).name == "forge-game_runtime.o"]
        original = Path(runtime["source"])
        check(forge.sha(original) == runtime["sha256"], "Sealed runtime source changed")
        src = out / "forge_prepare_runtime.cpp"
        anchor = "    job.source_2d_ticks=prepared-start;job.scene=r.scene;job.frame=r.frames;"
        src.write_text('#include <cstdint>\nextern "C" void sm64ds_forge_prepare(std::uint64_t, '
                       'std::uint64_t, const std::uint64_t*);\n' + forge.replace_once(
                           original.read_text(), anchor, anchor + "\n    sm64ds_forge_prepare(job.frame,job.scene,phase_tick);"))
        args = runtime["arguments"].copy()
        args[1:1] = ["-iquote", str(original.parent)]
        phase_obj = out / "forge-prepare-runtime.o"
        args[args.index("-c") + 1] = str(src)
        args[args.index("-o") + 1] = str(phase_obj)
        forge.run(*args)
        command[command.index(runtime["object"])] = str(phase_obj)
    if map_profile:
        ppu, = (u for u in units if Path(u["object"]).name == "forge-ppu.o")
        original = Path(ppu["source"])
        check(forge.sha(original) == ppu["sha256"], "Sealed PPU source changed")
        body = original.read_text()
        mark = "    const double cost_start=prepare_clock?prepare_clock():0.0;"
        begin = body.index(mark, body.index("bool ppu_prepare_native_affine("))
        end = body.index("\n}", begin)
        region = body[begin:end]
        for anchor, sample in (
            (mark, "forge_map::Snapshot sample{};sample.start=svcGetSystemTick();"),
            ("    sync_vram_views();", "sample.synced=svcGetSystemTick();"),
            ("    native_affine_consumer=true;native_affine_layers=behind!=nullptr;",
             "sample.admitted=svcGetSystemTick();ppu_affine_memo_miss=0;"),
            ("    const auto& map=*view->gpu_affine;", "sample.background=svcGetSystemTick();"),
            ("    layer=map;layer.overlay=nullptr;layer.overlay_generation=0;",
             "sample.finished=svcGetSystemTick();sample.raster=map.raster_generation;sample.overlay=map.overlay_generation;"
             "sample.miss=ppu_affine_memo_miss;sample.sprites=count;sample.layers=map.text_count;forge_map::latest=sample;"),
            ("        ++native_affine_cost.redraws;", "sample.redrawn=1;"),
            ("++native_affine_cost.full;", "sample.full=1;"),
        ):
            region = forge.replace_once(region, anchor, anchor + " " + sample)
        src = out / "forge_map_ppu.cpp"
        src.write_text('#include <3ds.h>\n#include "forge_map_profile.hpp"\n' + body[:begin] + region + body[end:])
        args = ppu["arguments"].copy()
        args[1:1] = ["-I" + str(ROOT / "tests/native_renderer")]
        obj = out / "forge-prepare-ppu.o"
        args[args.index("-c")+1] = str(src)
        args[args.index("-o")+1] = str(obj)
        forge.run(*args)
        command[command.index(ppu["object"])] = str(obj)
    if display:
        command[1:1] = ["-Wl,--wrap=gspPresentBuffer", "-Wl,--wrap=gspSetEventCallback"]
    if uploads:
        command[1:1] = ["-Wl,--wrap=" + symbol for symbol in (
            "_ZN6sm64ds6render14Citro3DBackend18upload_frame_imageEPKmRNS0_6HandleINS0_10TextureTagEEEbPmPbm",
            "GSPGPU_FlushDataCache", "svcStoreProcessDataCache")]
    if base_cost:
        command.insert(1, "-Wl,--wrap=_ZN3ntr19ppu_compose_2d_baseENS_21PpuPreparedCandidatesERNS_11FramebufferE")
    elf = out / (name + ".elf")
    candidate = tmp / elf.name
    command[command.index("-o") + 1] = str(candidate)
    run_link(command, out, name, check=True)
    check_cache_code(Path(command[0]).with_name("arm-none-eabi-objdump"), candidate, int(out.name.removeprefix("build")))
    if actor_profile:
        check(b"/actors-%02d.csv\0" in candidate.read_bytes(), "Forge-Profile lacks the actor CSV writer")
        symbols = forge.run(Path(command[0]).with_name("arm-none-eabi-nm"), "--defined-only", candidate,
                            capture_output=True, text=True).stdout.split()
        missing = [s for s in ACTOR_PROFILE_WRAPS if "__wrap_" + s not in symbols]
        check(not missing, f"Forge-Profile lacks actor profile wraps: {missing}")
    if elf.exists():
        check(forge.sha(candidate) == forge.sha(elf), f"Sealed {name} ELF differs")
    else:
        os.link(candidate, elf)
    return elf


def extract(cia, directory):
    directory.mkdir()
    forge.run(CTRTOOL, "-q", "-p", "--exheader=exheader", "--exefsdir=exefs",
              "--romfs=image.romfs", "--romfsdir=banks", cia, cwd=directory)


ROM_DERIVED = re.compile(r"(?:^|/)native/[^/]+\.(?:nmd|nim)$|\.sm64ds$", re.I)


def check_code_only(checked):
    """The CIA must carry no ROM-derived data: no RomFS image, and nothing
    that looks like a native bank or a game-data package if one appears."""
    files = sorted(str(p.relative_to(checked / "banks")) for p in (checked / "banks").rglob("*")
                   if p.is_file()) if (checked / "banks").is_dir() else []
    derived = [name for name in files if ROM_DERIVED.search(name)]
    check(not derived, f"CIA RomFS carries ROM-derived data: {derived[:5]} ({len(derived)} files)")
    check(not files and not (checked / "image.romfs").exists(), f"Unexpected RomFS in a code-only CIA: {files[:5]}")
    return files


def code_only_rsf(text):
    # The recovered RSF appends a RomFS root for the installed bank set.
    return forge.replace_once(text, '\nRomFs:\n  RootPath: "romfs"\n', "\n")


def package(elf, is_forge, tmp, number, destination=None):
    check(forge.sha(HARDWARE_CIA) == "c86912bbc319bb17011bf56b4da04d25bbf775f18534ab42df379f8664ba55a6",
          "Recovered hardware CIA mismatch")
    if number >= DATA_PACKAGE_BUILD:
        return package_code_only(elf, is_forge, tmp, number, destination)
    base = tmp / "baseline"
    extract(HARDWARE_CIA, base)
    check(forge.sha(base / "image.romfs") == forge.ORIGINAL_SHA, "Original bank image mismatch")
    rsf = forge.HARDWARE / "native-test.rsf"
    icon, banner = forge.HARDWARE / "icon.smdh", forge.HARDWARE / "banner.bnr"
    image = base / "image.romfs"
    expected = forge.manifest(base / "banks")
    options = []
    title = 0x000400000F536500
    if is_forge:
        # Reuse the baseline packed image only after checking every file against
        # beta-02 and the owner's local pack. Its container metadata stays identical.
        packed = tmp / "forge-baseline"
        check(forge.sha(FORGE_BASELINE) == FORGE_BASELINE_SHA, "Submitted Forge baseline mismatch")
        extract(FORGE_BASELINE, packed)
        expected[Path("mario.sm64ds")] = forge.sha(ROOT / "local/mario.sm64ds")
        check(forge.manifest(packed / "banks") == expected, "Unexpected Forge baseline game data")
        image = packed / "image.romfs"
        title = 0x000400000F7E5200
        check("0x000400000F7E5200" in (forge.DEVICE / "port.h").read_text(), "Forge title ID changed")
        replacement = forge.replace_once(rsf.read_text(), "UniqueId: 0xF5365", "UniqueId: 0xF7E52")
        rsf = elf.parent / "forge.rsf"
        if rsf.exists():
            check(rsf.read_text() == replacement, "Staged Forge title profile differs")
        else:
            rsf.write_text(replacement)
        icon, banner = packed / "exefs/icon.bin", packed / "exefs/banner.bin"
        options = ["-ver", "3"]
    # The Mac makerom seeds CIA metadata with time(0). Pin it for repeatable CIAs.
    clock = tmp / "clock.c"
    clock.write_text(f"""#include <time.h>
static time_t fixed(time_t *p) {{ if(p) *p={EPOCH}; return {EPOCH}; }}
__attribute__((used, section("__DATA,__interpose")))
static const struct {{ time_t (*new_fn)(time_t *), (*old_fn)(time_t *); }} entry={{fixed,time}};
""")
    dylib = tmp / "clock.dylib"
    forge.run("cc", "-dynamiclib", clock, "-o", dylib)
    cia = tmp / (elf.stem + ".cia")
    forge.run(MAKEROM, "-f", "cia", "-target", "t", "-exefslogo", *options, "-elf", elf,
              "-rsf", rsf, "-icon", icon, "-banner", banner, "-romfs", image, "-o", cia,
              cwd=tmp, env={**os.environ, "DYLD_INSERT_LIBRARIES": str(dylib)})
    checked = tmp / "checked"
    extract(cia, checked)
    ex = (checked / "exheader").read_bytes()[:0x400]
    profile(ex, title)
    code, segments, bss = elf_image(elf.read_bytes())
    for off, segment in zip((0x10, 0x20, 0x30), segments):
        check(struct.unpack_from("<III", ex, off) == (segment["address"], segment["pages"], segment["size"]),
              "ELF segment mismatch")
    check(struct.unpack_from("<I", ex, 0x3c)[0] == bss, "ELF BSS mismatch")
    check((checked / "exefs/code.bin").read_bytes() == code, "Executable differs from ELF")
    check(f"BUILD {number}\0".encode() in code and all(
        f"BUILD {old}\0".encode() not in code for old in (148, 149)), "Inconsistent build identity")
    stage_marker = b"INTERIOR\0" if elf.stem.endswith("-Forge-Interior") else b"JOURNEY\0"
    for marker in (b"sdmc:/3ds/forge.test/active\0", b"sdmc:/3ds/forge.test/out/stage.txt\0",
                   stage_marker, b"romfs:/mario.sm64ds\0", b",worker_start_tick,source_2d_ticks,"):
        check((marker in code) == is_forge, f"Unexpected trigger/profile marker {marker!r}")
    check(forge.sha(checked / "image.romfs") == forge.sha(image), "Packaged RomFS mismatch")
    check(forge.manifest(checked / "banks") == expected, "Unexpected RomFS files")
    for original, member in ((icon, "icon.bin"), (banner, "banner.bin")):
        check(forge.sha(original) == forge.sha(checked / "exefs" / member), "Artwork mismatch")
    if not is_forge:
        verify(cia, elf, native_test=True)
    dest = (destination or DIST) / cia.name
    # Never replace a delivered numbered artifact with different bytes.
    if dest.exists():
        check(forge.sha(dest) == forge.sha(cia), f"{dest} already exists with different bytes")
    else:
        cia.chmod(0o600)
        os.link(cia, dest)
    receipt = dict(cia=str(dest), sha256=forge.sha(cia), elf=str(elf), elf_sha256=forge.sha(elf),
                   code_sha256=hashlib.sha256(code).hexdigest(), title_id=f"{title:016X}",
                   romfs_sha256=forge.sha(image), romfs_files=len(expected), bytes=cia.stat().st_size)
    (elf.parent / (elf.stem + ".json")).write_text(json.dumps(receipt, indent=2) + "\n")
    print(json.dumps(receipt, indent=2), flush=True)


def package_code_only(elf, is_forge, tmp, number, destination=None):
    """BUILD162+: no RomFS. Game data and banks come from data.sm64ds on the SD."""
    rsf_text = code_only_rsf((forge.HARDWARE / "native-test.rsf").read_text())
    icon, banner = forge.HARDWARE / "icon.smdh", forge.HARDWARE / "banner.bnr"
    options = []
    title = 0x000400000F536500
    rsf = elf.parent / "manual.rsf"
    if is_forge:
        # Only the Forge artwork is reused from the submitted baseline.
        packed = tmp / "forge-baseline"
        check(forge.sha(FORGE_BASELINE) == FORGE_BASELINE_SHA, "Submitted Forge baseline mismatch")
        extract(FORGE_BASELINE, packed)
        icon, banner = packed / "exefs/icon.bin", packed / "exefs/banner.bin"
        title = 0x000400000F7E5200
        check("0x000400000F7E5200" in (forge.DEVICE / "port.h").read_text(), "Forge title ID changed")
        rsf_text = forge.replace_once(rsf_text, "UniqueId: 0xF5365", "UniqueId: 0xF7E52")
        rsf = elf.parent / "forge-code-only.rsf"
        options = ["-ver", "3"]
    if rsf.exists():
        check(rsf.read_text() == rsf_text, f"Staged title profile {rsf.name} differs")
    else:
        rsf.write_text(rsf_text)
    clock = tmp / "clock.c"
    clock.write_text(f"""#include <time.h>
static time_t fixed(time_t *p) {{ if(p) *p={EPOCH}; return {EPOCH}; }}
__attribute__((used, section("__DATA,__interpose")))
static const struct {{ time_t (*new_fn)(time_t *), (*old_fn)(time_t *); }} entry={{fixed,time}};
""")
    dylib = tmp / "clock.dylib"
    forge.run("cc", "-dynamiclib", clock, "-o", dylib)
    cia = tmp / (elf.stem + ".cia")
    work = tmp / "makerom"
    work.mkdir()  # No romfs/ here: makerom must not pick up a RomFS root.
    forge.run(MAKEROM, "-f", "cia", "-target", "t", "-exefslogo", *options, "-elf", elf,
              "-rsf", rsf, "-icon", icon, "-banner", banner, "-o", cia,
              cwd=work, env={**os.environ, "DYLD_INSERT_LIBRARIES": str(dylib)})
    checked = tmp / "checked"
    extract(cia, checked)
    check_code_only(checked)
    ex = (checked / "exheader").read_bytes()[:0x400]
    profile(ex, title)
    code, segments, bss = elf_image(elf.read_bytes())
    for off, segment in zip((0x10, 0x20, 0x30), segments):
        check(struct.unpack_from("<III", ex, off) == (segment["address"], segment["pages"], segment["size"]),
              "ELF segment mismatch")
    check(struct.unpack_from("<I", ex, 0x3c)[0] == bss, "ELF BSS mismatch")
    check((checked / "exefs/code.bin").read_bytes() == code, "Executable differs from ELF")
    check(f"BUILD {number}\0".encode() in code and all(
        f"BUILD {old}\0".encode() not in code for old in (148, 149, number - 1)), "Inconsistent build identity")
    for marker in (b"sdmc:/3ds/forge.test/active\0", b"sdmc:/3ds/forge.test/out/stage.txt\0",
                   b"JOURNEY\0", b",worker_start_tick,source_2d_ticks,"):
        check((marker in code) == is_forge, f"Unexpected trigger/profile marker {marker!r}")
    # Both builds read the same SD package and serve the banks from it.
    for marker in (b"sdmc:/3ds/sm64ds/data.sm64ds\0", b"s64:/native\0", b"Native banks root=%s indexed=%u\n"):
        check(marker in code, f"Missing data.sm64ds marker {marker!r}")
    for marker in (b"romfs:/", b"prepared.sm64ds", b"ROM preparation format"):
        check(marker not in code, f"Code still references {marker!r}")
    for original, member in ((icon, "icon.bin"), (banner, "banner.bin")):
        check(forge.sha(original) == forge.sha(checked / "exefs" / member), "Artwork mismatch")
    report = verify(cia, elf, public_beta=True, expected_title_id=title)
    check(report["title_id"] == f"{title:016X}" and not report["romfs_present"], "Verifier profile mismatch")
    dest = (destination or DIST) / cia.name
    # Never replace a delivered numbered artifact with different bytes.
    if dest.exists():
        check(forge.sha(dest) == forge.sha(cia), f"{dest} already exists with different bytes")
    else:
        cia.chmod(0o600)
        os.link(cia, dest)
    receipt = dict(cia=str(dest), sha256=forge.sha(cia), elf=str(elf), elf_sha256=forge.sha(elf),
                   code_sha256=hashlib.sha256(code).hexdigest(), title_id=f"{title:016X}",
                   romfs_sha256=None, romfs_files=0, game_data=forge.DATA_PACKAGE,
                   native_banks="s64:/native", bytes=cia.stat().st_size)
    (elf.parent / (elf.stem + ".json")).write_text(json.dumps(receipt, indent=2) + "\n")
    print(json.dumps(receipt, indent=2), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", choices=("forge", "forge-reentry", "forge-visit", "forge-interior", "forge-base-cost", "forge-display", "forge-prepare", "forge-uploads", "forge-profile", "forge-auto-fps", "manual"))
    parser.add_argument("--build", type=int, choices=range(149,186))
    args = parser.parse_args()
    reentry = args.profile == "forge-reentry"
    visit = args.profile == "forge-visit"
    interior = args.profile == "forge-interior"
    base_cost = args.profile == "forge-base-cost"
    display = args.profile == "forge-display"
    uploads = args.profile == "forge-uploads"
    prepare = args.profile == "forge-prepare"
    profile = args.profile == "forge-profile"
    auto_fps = args.profile == "forge-auto-fps"
    if args.build is None:
        args.build = 150 if reentry else 162
    if reentry and args.build != 150:
        parser.error("forge-reentry requires BUILD150")
    if visit and args.build < 152:
        parser.error("forge-visit requires BUILD152 or later")
    if interior and args.build < 153:
        parser.error("forge-interior requires BUILD153 or later")
    if display and args.build < 153:
        parser.error("forge-display requires BUILD153 or later")
    if prepare and args.build < 154:
        parser.error("forge-prepare requires BUILD154 or later")
    if base_cost and args.build < 153:
        parser.error("forge-base-cost requires BUILD153 or later")
    if auto_fps and args.build < AUTO_FPS_BUILD:
        parser.error("forge-auto-fps requires BUILD168 or later (its sealed Forge-Tour first)")
    if profile and args.build < 164:
        parser.error("forge-profile requires BUILD164 or later (its sealed Forge-Tour first)")
    is_forge = args.profile != "manual"
    name = f"SM64DS-BUILD{args.build}-" + {"forge-reentry":"Forge-Reentry", "forge-visit":"Forge-Visit", "forge-interior":"Forge-Interior",
                                            "forge-uploads":"Forge-Uploads", "forge-prepare":"Forge-Prepare", "forge-display":"Forge-Display", "forge-base-cost":"Forge-Base-Cost", "forge-profile":"Forge-Profile", "forge-auto-fps":"Forge-AutoFPS", "forge":"Forge-Tour", "manual":"Manual"}[args.profile]
    out = forge.HARDWARE.parent / f"build{args.build}"
    # A new single-visit driver can reuse a sealed Tour for the control side
    # of a hardware comparison. Never regenerate an older gameplay baseline.
    new_control = (visit and args.build == 154 and not (out / (name + ".json")).exists())
    if args.build < 162 and not new_control:
        check((out / (name + ".json")).is_file(), f"Missing sealed receipt for {name}")
        receipt = json.loads((out / (name + ".json")).read_text())
        check(forge.sha(out / (name + ".elf")) == receipt["elf_sha256"] and
              forge.sha(DIST / (name + ".cia")) == receipt["sha256"], f"Sealed {name} differs")
        print(json.dumps(receipt, indent=2))
        return
    if args.build >= DATA_PACKAGE_BUILD and not (out / (name + ".json")).exists():
        version = (PRODUCTION / "options/build_version.hpp").read_text()
        check(f"#define SM64DS_BUILD_NUMBER {args.build}\n" in version,
              f"source build_version.hpp is not BUILD {args.build}")
    out.mkdir(parents=True, exist_ok=True)
    with (out / "build.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        with tempfile.TemporaryDirectory(prefix=f"sm64ds-build{args.build}-") as temp:
            if profile or auto_fps:
                check((out / f"SM64DS-BUILD{args.build}-Forge-Tour.json").is_file(),
                      f"{args.profile} derives from the sealed BUILD{args.build} Forge-Tour: build that first")
            elf = (link_tour_driver(out, name, Path(temp), visit, interior, base_cost, display, prepare, uploads, profile, auto_fps)
                   if reentry or visit or interior or base_cost or display or prepare or uploads or profile or auto_fps
                   else compile_and_link(out, is_forge, name, args.build))
            package(elf, is_forge, Path(temp), args.build)


if __name__ == "__main__":
    main()
