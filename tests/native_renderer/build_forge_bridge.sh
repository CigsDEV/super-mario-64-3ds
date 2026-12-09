#!/bin/zsh
# Local-only build. Outputs live in the project's ignored build/ and dist/.
set -eu
root=${0:A:h:h:h}
forge="$root/../../TOOLS/FORGE STORE"
ft="$forge/tools/forge-test"
art=${FORGE_TEST_BUILD:-$forge/3ds/build/forge-test-old}
export DEVKITPRO=${DEVKITPRO:-$HOME/devkitpro}
export DEVKITARM=${DEVKITARM:-$DEVKITPRO/devkitARM}
arm="$DEVKITARM/bin/arm-none-eabi"
work="$root/build/forge-bridge"
cia=sm64ds-beta-02-forge-bridge.cia
source_file="$root/tests/native_renderer/forge_bridge.cpp"
host_program=host
host_result=host-check.csv
elf=bridge.elf
typeset -a host_sources host_flags arm_objects arm_includes
host_flags=(-Wall -Wextra -Werror)
if [[ ${1:-} == --base ]]; then
    number=${2:?Pass the numbered gameplay build}
    stage="$root/build/native-renderer/playable-r1/hardware/build$number"
    port="$root/build/native-renderer/game-runtime-20261026-r1/source/port"
    cia="SM64DS-BUILD$number-Forge-PPU.cia"
    source_file="$root/tests/native_renderer/ppu_base.cpp"
    host_program=ppu-base-host
    host_result=ppu-base-check.txt
    elf=ppu-base.elf
    arm_includes=(-I"$stage/include" -I"$port/ntr/include" -I"$port")
    host_sources=("$stage/ppu.cpp")
    host_flags=($arm_includes -ffunction-sections -fdata-sections -Wl,-dead_strip)
    arm_objects=("$stage/forge-ppu.o")
    python3 -B - "$stage" <<'PY'
from pathlib import Path
from hashlib import sha256
import json, sys
stage = Path(sys.argv[1])
row, = (r for r in json.loads((stage / 'forge-compile.json').read_text())
        if Path(r['object']).name == 'forge-ppu.o')
for key, digest in [('source', 'sha256'), ('object', 'object_sha256')]:
    assert sha256(Path(row[key]).read_bytes()).hexdigest() == row[digest]
PY
elif [[ ${1:-} == --tiles ]]; then
    stage="$root/build/native-renderer/playable-r1/hardware/build155"
    cia=SM64DS-BUILD155-Forge-Tiles.cia
    source_file="$root/tests/native_renderer/forge_tile_cost.cpp"
    host_program=tiles-host
    host_result=tiles-check.csv
    elf=tiles.elf
    arm_includes=(-I"$root/source/native_renderer")
    host_sources=("$root/source/native_renderer/interface_image.cpp")
    host_flags=($arm_includes -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,-dead_strip)
    # Compare against the exact tile writer in the linked gameplay executable.
    obj=$(python3 -B - "$stage/forge-link.json" <<'PYOBJECT'
import hashlib, json, sys
from pathlib import Path
obj, = [Path(arg) for arg in json.loads(Path(sys.argv[1]).read_text()) if arg.endswith('/interface_image.o')]
assert hashlib.sha256(obj.read_bytes()).hexdigest() == "624b7e11dc9fb24a825cf4a5dfadb3ef722390164dc606153bed803495f6b4da"
print(obj)
PYOBJECT
)
    arm_objects=("$obj")
elif (( $# )); then
    print -u2 "Usage: $0 [--base build-number | --tiles]"
    exit 2
fi
mkdir -p "$work" "$root/dist"
cd "$work"
# The component exercises the working tree's compositor. Record its source
# digests alongside the resulting CIA digest for baseline/candidate comparisons.
shasum -a 256 "$root/source/integrated_native/renderer/bridge_composition.hpp" "$source_file"

"${CXX_HOST:-c++}" -O2 -std=c++17 $host_flags $host_sources "$source_file" -o "$host_program"
./"$host_program" > "$host_result"

flags=(-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -O2 -D__3DS__
       -mword-relocations -ffunction-sections -fdata-sections -Wall -Wextra -Werror
       -I"$DEVKITPRO/libctru/include" -I"$ft/device")
"$arm-gcc" $flags -std=gnu11 -c "$ft/device/port.c" -o port.o
"$arm-g++" $flags $arm_includes -std=gnu++17 -fno-exceptions -fno-rtti "$source_file" $arm_objects port.o \
    -specs=3dsx.specs -Wl,--gc-sections -L"$DEVKITPRO/libctru/lib" -lctru -lm -o "$elf"
"$DEVKITPRO/tools/bin/makerom" -f cia -o "$cia" -elf "$elf" -rsf "$art/smoke.rsf" \
    -icon "$art/smoke.icn" -banner "$art/banner.bnr" -target t -ver 3
(cd "$art" && python3 -B "$ft/tests/package.py" "$work/$cia" "$art/smoke.icn")
python3 -B - "$ft/mac" "$cia" <<'PY'
import sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
import forge
if forge.title(Path(sys.argv[2])) != forge.TARGET:
    raise SystemExit("Package title ID differs from the Forge receiver's test slot")
PY
install -m 600 "$cia" "$root/dist/$cia"
shasum -a 256 "$root/dist/$cia"
