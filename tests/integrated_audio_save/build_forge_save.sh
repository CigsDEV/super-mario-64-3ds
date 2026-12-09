#!/bin/zsh
# Dedicated Forge test-slot CIA. Build only; no queue or device access.
set -eu
root=${0:A:h:h:h}
tests=${0:A:h}
work="$root/build/forge-save"
forge="$root/../../TOOLS/FORGE STORE"
ft="$forge/tools/forge-test"
art=${FORGE_TEST_BUILD:-$forge/3ds/build/forge-test-old}
export DEVKITPRO=${DEVKITPRO:-$HOME/devkitpro}
export DEVKITARM=${DEVKITARM:-$DEVKITPRO/devkitARM}
arm="$DEVKITARM/bin/arm-none-eabi"
vendor="$root/third_party/sm64ds-3ds"
repo="$vendor/sm64ds-decomp"
baseline="$root/build/native-renderer/game-runtime-20261026-r1/source"
base="$work/port/platform/3ds"
mkdir -p "$work/port/hal" "$base" "$root/dist"
cd "$work"
python3 -B - "$root" "$work" "$vendor" "$repo" "$baseline" <<'PY'
import hashlib, json, shutil, subprocess, sys
from pathlib import Path
root, work, vendor, repo, baseline = map(Path, sys.argv[1:])
sys.path.insert(0,str(root/'tools'))
sys.path.insert(0,str(vendor/'port/tools'))
import prepare_integrated_save as save
from menu_sources import generate
lock = json.loads((root/'reference-native.lock.json').read_text())
assert subprocess.check_output(['git','-C',repo,'rev-parse','HEAD'],text=True).strip() == lock['decomp_commit']
for name in ('port/hal/save_cart.cpp','port/tools/menu_sources.py'):
    assert hashlib.sha256((vendor/name).read_bytes()).hexdigest() == lock['vendored_files_sha256'][name]
generate(repo/'src/func_ov007_020cc600.c',work/'dispatcher.c')
cart = work/'port/hal/save_cart.cpp'
shutil.copyfile(vendor/'port/hal/save_cart.cpp',cart)
save.prepare(work)
# The recovered BUILD149 input relocates only the default save directory.
recovered = (baseline/'port/hal/save_cart.cpp').read_text()
if save.once(recovered,'sdmc:/3ds/sm64ds/save.sav','sdmc:/sm64ds/save.sav') != cart.read_text():
    raise ValueError("cart HAL differs from the recovered baseline")
header = 'port/platform/3ds/atomic_file.hpp'
if (work/header).read_bytes() != (baseline/header).read_bytes():
    raise ValueError("atomic storage differs from the recovered baseline")
# The only fixture substitution in the integrated HAL is the path selector.
selector = '''    const char* path=std::getenv("SM64DS_SAVE_PATH");
    return path && *path ? path : "sdmc:/sm64ds/save.sav";'''
cart.write_text('#include "port.h"\n' + save.once(cart.read_text(),selector,'    return FT_OUTPUT "/slots.bin";'))
PY
common=(-fno-strict-aliasing -fsigned-char -Wall -Wextra -Werror -I"$repo/include")
cpp=(-std=gnu++17 -DSM64DS_PLATFORM_PC -I"$ft/device" -I"$base")
sources=(port/hal/save_cart.cpp
    "$repo/src/_ZN8SaveData16SetDefaultValuesEP12FileSaveData.cpp"
    "$repo/src/_ZN8SaveData12ReadFileDataEjP12FileSaveData.cpp"
    "$repo/src/_ZN8SaveData8SaveFileEjP12FileSaveData.cpp"
    "$repo/src/_ZN8SaveData13EraseSaveFileEjPc.cpp"
    "$tests/forge_slots.cpp" "$tests/forge_restart.cpp")
san=(-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all)
clang -std=gnu11 $common $san -c dispatcher.c -o host-dispatch.o
clang -std=gnu11 $common $san -c "$repo/src/func_02013c84.c" -o host-copy.o
clang++ $common $cpp $san $sources host-dispatch.o host-copy.o -o host
python3 -B "$tests/check_forge_restart.py" "$work/host"

flags=(-march=armv6k -mtune=mpcore -mfpu=vfp -mfloat-abi=hard -mtp=soft -O2
       -D__3DS__ -mword-relocations -ffunction-sections -fdata-sections
       -isystem "$DEVKITPRO/libctru/include")
# BUILD149 reused beta-02's compiled save/menu objects. Link those same
# objects; only the cart HAL needs recompilation to hardwire the private SD.
obj="$baseline/build3ds/cmake/CMakeFiles"
menu="$obj/sm64ds_menu.dir/menu-native/src"
save_file=("$obj"/smoke_player.dir/**/_ZN8SaveData8SaveFileEjP12FileSaveData.o)
(( ${#save_file} == 1 ))
retail=("$menu"/{func_ov007_020cc600,func_02013c84,_ZN8SaveData16SetDefaultValuesEP12FileSaveData,_ZN8SaveData12ReadFileDataEjP12FileSaveData,_ZN8SaveData13EraseSaveFileEjPc}.o
        "$save_file[1]" "$obj/smoke_player.dir/platform/3ds/native_renderer/save_writer.o")
"$arm-gcc" -std=gnu11 $flags -I"$ft/device" -c "$ft/device/port.c" -o port.o
"$arm-g++" $flags $common $cpp -fno-exceptions -fno-rtti port/hal/save_cart.cpp \
    "$tests/forge_slots.cpp" "$tests/forge_restart.cpp" $retail port.o \
    -specs=3dsx.specs -Wl,--gc-sections,--wrap=sm64ds_save_write_behind \
    -L"$DEVKITPRO/libctru/lib" -lctru -lm -o save.elf
cia=sm64ds-beta-02-forge-save.cia
"$DEVKITPRO/tools/bin/makerom" -f cia -o "$cia" -elf save.elf -rsf "$art/smoke.rsf" \
    -icon "$art/smoke.icn" -banner "$art/banner.bnr" -target t -ver 3
(cd "$art" && python3 -B "$ft/tests/package.py" "$work/$cia" "$art/smoke.icn")
python3 -B - "$ft/mac" "$cia" <<'PY'
import sys
from pathlib import Path
sys.path.insert(0,sys.argv[1])
import forge
if forge.title(Path(sys.argv[2])) != forge.TARGET:
    raise SystemExit("wrong Forge test title")
PY
install -m 600 "$cia" "$root/dist/$cia"
shasum -a 256 "$root/dist/$cia"
