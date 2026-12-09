#!/usr/bin/env python3
"""Build the private Forge gameplay CIA from the recovered beta-02 game objects."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[3]
NATIVE = ROOT / "build/native-renderer"
BASE = NATIVE / "game-runtime-20261026-r1/source"
PLATFORM = BASE / "port/platform/3ds"
RENDERER = PLATFORM / "native_renderer"
BUILD = BASE / "build3ds"
TARGET = BUILD / "cmake/CMakeFiles/smoke_player.dir"
HARDWARE = NATIVE / "playable-r1/hardware/build148"
OUT = ROOT / "build/forge-gameplay"
NAME = "sm64ds-beta-02-forge-gameplay"
FORGE = ROOT.parents[1] / "TOOLS/FORGE STORE"
DEVICE = FORGE / "tools/forge-test/device"
ORIGINAL = NATIVE / "beta-02/original.romfs"
ORIGINAL_SHA = "1c14a89df9daa34ae5d61b04636b0481b608da1ed34fc538c2c35e23ad1e3835"
LOAD = "_ZN7enhance9load_fileEPKcRNS_8SettingsEPNS_11ParseReportE"
SAVE = "_ZN7enhance15save_file_asyncEPKcRKNS_8SettingsE"

sys.path[:0] = [str(BUILD), str(ROOT / "tools")]


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"Expected one occurrence of {old!r} in recovered build")
    return text.replace(old, new)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(*args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


DATA_PACKAGE = "sdmc:/3ds/sm64ds/data.sm64ds"


def data_package_entry(entry):
    """BUILD162+: code-only CIA. The native-test entry takes its banks from
    data.sm64ds (s64:/native, mounted by rom_setup_3ds) and has no RomFS."""
    entry = replace_once(entry, ' romfsInit();\n', '')
    return replace_once(entry, 'setenv("SM64DS_FRESH_NATIVE_ASSETS","romfs:/native",1);',
                        'setenv("SM64DS_FRESH_NATIVE_ASSETS","s64:/native",1);')


def isolated_entry(setup_header=None):
    """Write the Forge game entry. With setup_header (the production v2
    rom_setup_3ds.hpp), the Tour reads the owner's data.sm64ds from the SD like
    the Manual build: no RomFS pack, no ROM preparation, no private copy."""
    if setup_header is not None:
        setup = Path(setup_header).read_text()
        if f'"{DATA_PACKAGE}"' not in setup or "romfs:" in setup or "packed_builder" in setup:
            raise ValueError("Production setup does not read only data.sm64ds")
        (OUT / "rom_setup_3ds.hpp").write_text(setup)
        entry = data_package_entry((PLATFORM / "game_entry.cpp").read_text())
        entry = replace_once(entry, "int main(){", "static int game_main(){")
        return finish_isolated_entry(entry)

    # The normal setup verifies and mounts every candidate. Try the private
    # RomFS pack once, after all SD candidates, before resorting to an EU ROM.
    setup = (PLATFORM / "rom_setup_3ds.hpp").read_text()
    setup = replace_once(setup, "    for(;;){\n        if(package.failure", '''
    bool tried_private_pack = false;
    for(;;){
        if(!package.found && !tried_private_pack){
            tried_private_pack = true;
            struct stat st{};
            if(::stat("romfs:/mario.sm64ds",&st)==0){
                package.path="romfs:/mario.sm64ds";
                package.found=true;
                package.failure=rom_discovery::Failure::None;
            }
        }
        if(package.failure''')
    setup = replace_once(setup, 'package=packed_assets::next("sdmc:/3ds/sm64ds",package.path.c_str());continue;',
                         '''if(tried_private_pack) package={};
                else package=packed_assets::next("sdmc:/3ds/sm64ds",package.path.c_str());
                continue;''')
    setup = replace_once(setup, '"sdmc:/3ds/sm64ds/prepared.sm64ds"', 'FT_ROOT "/prepared.sm64ds"')
    (OUT / "rom_setup_3ds.hpp").write_text(setup)

    entry = (PLATFORM / "game_entry.cpp").read_text()
    entry = replace_once(entry, "int main(){", "static int game_main(){")
    entry = replace_once(entry, ' romfsInit();', ' if(R_FAILED(romfsInit()))return 1;')
    return finish_isolated_entry(entry)


def finish_isolated_entry(entry):
    entry = replace_once(entry, ' setenv("SM64DS_SAVE_PATH","sdmc:/3ds/sm64ds/native-test.sav",1);',
                         ''' if(setenv("SM64DS_SAVE_PATH",FT_ROOT "/sm64ds-test.sav",1) ||
    setenv("SM64DS_SETTINGS","display.fps_lock=30;input.mode=0",1) ||
    setenv("SM64DS_FPS_LOCK","1",1))return 1;''')
    entry = replace_once(entry, ' keep_previous_log("sdmc:/3ds/sm64ds/native-test.log");std::freopen("sdmc:/3ds/sm64ds/native-test.log","w",stdout);stderr=stdout;',
                         ' if(!std::freopen(FT_OUTPUT "/game.log","w",stdout))return 1;\n stderr=stdout;')
    entry = replace_once(entry, " enhance::boot_apply();", ' enhance::boot_apply(FT_ROOT "/settings.ini");')
    entry = '#include "port.h"\n' + entry + '''
extern "C" int sm64ds_forge_main_result(int game_result);
int main(){
    if(!ft_begin())return 1;
    for(const char* path:{FT_ROOT "/sm64ds-test.sav", FT_ROOT "/sm64ds-test.sav.bak",
                          FT_ROOT "/sm64ds-test.sav.tmp"}){
        if(std::remove(path)!=0 && errno!=ENOENT)return sm64ds_forge_main_result(1);
    }
    return sm64ds_forge_main_result(game_main());
}

// The existing analog input and pause menu objects use their compiled-in INI path.
extern "C" bool __real_LOAD(const char*, enhance::Settings&, enhance::ParseReport*);
extern "C" bool __wrap_LOAD(const char*, enhance::Settings& s, enhance::ParseReport* r){
    return __real_LOAD(FT_ROOT "/settings.ini", s, r);
}
extern "C" bool __real_SAVE(const char*, const enhance::Settings&);
extern "C" bool __wrap_SAVE(const char*, const enhance::Settings& s){
    return __real_SAVE(FT_ROOT "/settings.ini", s);
}

// The hang watchdog bypasses stdio and writes report/log tails through FS:USER.
static FS_Path private_report(FS_Path p, char (&out)[128]){
    constexpr char prefix[]="/3ds/sm64ds/cuelgues";
    if(p.type!=PATH_ASCII)return p;
    const auto* path=static_cast<const char*>(p.data);
    if(std::strncmp(path,prefix,sizeof(prefix)-1))return p;
    std::snprintf(out,sizeof out,"%s%s",FT_OUTPUT + 5,path + sizeof(prefix)-1);
    return fsMakePath(PATH_ASCII,out);
}
extern "C" Result __real_FSUSER_OpenFile(Handle*,FS_Archive,FS_Path,u32,u32);
extern "C" Result __wrap_FSUSER_OpenFile(Handle* h,FS_Archive a,FS_Path p,u32 f,u32 attr){
    char path[128];return __real_FSUSER_OpenFile(h,a,private_report(p,path),f,attr);
}
extern "C" Result __real_FSUSER_CreateDirectory(FS_Archive,FS_Path,u32);
extern "C" Result __wrap_FSUSER_CreateDirectory(FS_Archive a,FS_Path p,u32 attr){
    char path[128];return __real_FSUSER_CreateDirectory(a,private_report(p,path),attr);
}
'''.replace("__real_LOAD", "__real_" + LOAD).replace("__wrap_LOAD", "__wrap_" + LOAD).replace(
        "__real_SAVE", "__real_" + SAVE).replace("__wrap_SAVE", "__wrap_" + SAVE)
    path = OUT / "game_entry.cpp"
    path.write_text(entry)
    return path


def flags(language, original=None):
    make = (TARGET / "flags.make").read_text()
    variables = {f"$({language}_{key})": shlex.split(
        re.search(rf"^{language}_{key} = (.*)$", make, re.M)[1])
        for key in ("DEFINES", "INCLUDES", "FLAGS")}
    if original is None:
        return [flag for group in variables.values() for flag in group]

    # Replay the source-specific CMake recipe, including its private defines.
    # The launcher only postprocesses HAL/ntr objects. Dependency and output
    # paths belong to the recovered build and must not be replayed.
    build_make = (TARGET / "build.make").read_text()
    recipe, = [line for line in build_make.splitlines()
               if " -MD " in line and line.endswith(f'/{original}.cpp"')]
    tokens = shlex.split(recipe)
    first = tokens.index("$(CXX_DEFINES)")
    args = [flag for token in tokens[first:tokens.index("-MD")]
            for flag in variables.get(token, [token])]
    if "-DSM64DS_FRESH_NATIVE_GAME=1" not in args:
        raise ValueError(f"{original} recipe lacks the fresh native game integration")
    return args


def build_elf():
    from compiler_link import run_link
    command = json.loads((BUILD / "menu-compile/native-test-game-main-link-command.json").read_text())
    cxx = Path(command[0])
    os.environ["DEVKITARM"] = str(cxx.parents[1])
    os.environ["DEVKITPRO"] = str(cxx.parents[2])
    os.environ["PATH"] = str(cxx.parent) + os.pathsep + os.environ["PATH"]
    def compile_unit(source, obj, language="CXX", extra=(), original=None):
        compiler = cxx if language == "CXX" else cxx.with_name("arm-none-eabi-gcc")
        run(compiler, *flags(language, original), *extra, "-I" + str(DEVICE), "-c", source, "-o", OUT / obj)
        return str(OUT / obj)

    # Copy just the two production Forge guards into the generated baseline.
    # Other concurrent production edits (especially frame pacing) stay out.
    generated = (RENDERER / "game_runtime.cpp").read_text()
    production = (ROOT / "source/integrated_native/renderer/game_runtime.cpp").read_text()
    for anchor in ("using namespace sm64ds::render;", "    w.timeline.push(row);"):
        hook = re.search(re.escape(anchor) + r"\n#ifdef SM64DS_FORGE_TEST\n[^\n]*sm64ds_forge_frame[^\n]*\n#endif", production)
        if not hook:
            raise ValueError(f"Missing production Forge hook after {anchor}")
        if hook[0] not in generated:
            generated = replace_once(generated, anchor, hook[0])
    runtime = OUT / "game_runtime.cpp"
    runtime.write_text(generated)
    extra = ("-DSM64DS_FORGE_TEST=1",)
    replacements = {
        "/game_entry.o": compile_unit(isolated_entry(), "game_entry.o", extra=("-DSM64DS_NATIVE_TEST_BUILD=1",)),
        "/native_renderer/game_runtime.o": compile_unit(runtime, "game_runtime.o", extra=extra, original="game_runtime"),
        "/native_renderer/test_mode.o": compile_unit(ROOT / "tests/native_renderer/forge_gameplay.cpp", "forge_gameplay.o", extra=extra, original="test_mode"),
    }
    for suffix, replacement in replacements.items():
        index, = [i for i, arg in enumerate(command) if arg.endswith(suffix)]
        command[index] = replacement
    command[1:1] = [compile_unit(DEVICE / "port.c", "port.o", "C"),
                    *["-Wl,--wrap=" + symbol for symbol in (LOAD, SAVE, "FSUSER_OpenFile", "FSUSER_CreateDirectory")]]
    elf = OUT / (NAME + ".elf")
    command[command.index("-o") + 1] = str(elf)
    (OUT / "link-command.json").write_text(json.dumps(command, indent=2) + "\n")
    run_link(command, OUT, NAME, check=True)
    print(elf, flush=True)
    return elf


def manifest(directory):
    return {p.relative_to(directory): sha(p) for p in directory.rglob("*") if p.is_file()}


def package(elf, pack):
    from verify_integrated_cia import elf_image, profile
    ctrtool = os.getenv("CTRTOOL") or shutil.which("ctrtool") or Path.home() / "dkp-work/src-tools/Project_CTR/ctrtool/bin/ctrtool"
    makerom = os.getenv("MAKEROM") or shutil.which("makerom") or ROOT.parent / "MARIO KART 64/Tools/bin/makerom"
    art = Path(os.getenv("FORGE_TEST_BUILD", FORGE / "3ds/build/forge-test-old"))
    if sha(ORIGINAL) != ORIGINAL_SHA:
        raise ValueError("Recovered original.romfs differs from published beta-02")
    title_id = int(re.search(r"#define FT_GAME_ID\s+(0x[0-9A-Fa-f]+)", (DEVICE / "port.h").read_text())[1], 16)
    rsf = replace_once((HARDWARE / "native-test.rsf").read_text(), "UniqueId: 0xF5365",
                       f"UniqueId: 0x{(title_id >> 8) & 0xffffff:X}")
    rsf_path = OUT / "forge.rsf"
    rsf_path.write_text(rsf)
    with TemporaryDirectory(prefix="sm64ds-forge-") as tmp:
        work = Path(tmp)
        romfs_args = ["-romfs", ORIGINAL]
        if pack is not None:
            romfs = work / "romfs"
            run(ctrtool, "-q", "-p", "--romfs=original.romfs", "--romfsdir=romfs",
                HARDWARE / "SM64DS-Native-BUILD148.cia", cwd=work)
            if sha(work / "original.romfs") != ORIGINAL_SHA:
                raise ValueError("Recovered BUILD148 does not contain the published bank set")
            shutil.copyfile(pack, romfs / "mario.sm64ds")
            expected = manifest(romfs)
            romfs_args = []  # makerom uses the original RSF RootPath (romfs).
        candidate = work / (NAME + ".cia")
        run(makerom, "-f", "cia", "-target", "t", "-exefslogo", "-ver", "3", "-elf", elf,
            "-rsf", rsf_path, "-icon", art / "smoke.icn", "-banner", art / "banner.bnr",
            *romfs_args, "-o", candidate, cwd=work)
        run(ctrtool, "-q", "-p", "--exheader=exheader", "--exefsdir=exefs", "--romfs=packaged.romfs", "--romfsdir=verify", candidate, cwd=work)
        profile((work / "exheader").read_bytes()[:0x400], title_id)
        if (work / "exefs/code.bin").read_bytes() != elf_image(elf.read_bytes())[0]:
            raise ValueError("CIA executable differs from linked ELF")
        if pack is None and sha(work / "packaged.romfs") != ORIGINAL_SHA:
            raise ValueError("CIA RomFS differs from requested image")
        if pack is not None and manifest(work / "verify") != expected:
            raise ValueError("Packaged bank or owner pack differs from source")
        destination = ROOT / "dist" / candidate.name
        destination.parent.mkdir(exist_ok=True)
        staging = destination.with_suffix(".cia.tmp")
        shutil.copyfile(candidate, staging)
        staging.chmod(0o600)
        staging.replace(destination)
        print(f"{sha(destination)}  {destination}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sd-pack-only", action="store_true", help="Use the exact published RomFS and load game data from the owner's SD.")
    options = parser.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    pack = ROOT / "local/mario.sm64ds"
    with (OUT / "build.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        package(build_elf(), None if options.sd_pack_only or not pack.is_file() else pack)


if __name__ == "__main__":
    main()
