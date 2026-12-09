"""Host integration check. A chainload exits the process and runs the same executable again."""
import hashlib
import json
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tools/native_renderer/pipeline"))
from analyze_forge_gameplay import analyze


def test_forge_reentry():
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        (work / "3ds.h").write_text("""#pragma once
#include <cstdint>
using u32=uint32_t; using u64=uint64_t;
inline int APT_CheckNew3DS(bool* b){*b=false;return 0;}
#define R_FAILED(r) ((r)<0)
void aptSetChainloaderToSelf();
""")
        (work / "port.h").write_text("""#define FT_OUTPUT "."
extern "C" int ft_finish(int,const char*);
extern "C" unsigned ft_frames();
""")
        exe = work / "fixture"
        subprocess.run(["c++", "-std=c++17", "-I", tmp, "-I", ROOT / "source/native_renderer",
                        "-I", ROOT / "source/integrated_native/renderer", HERE / "forge_reentry_host.cpp",
                        "-o", exe], check=True)
        def boot(step, age):
            return subprocess.run([exe, str(step), str(age)], cwd=work).returncode

        def result():
            files = {p.name: {"sha256": hashlib.sha256(p.read_bytes()).hexdigest()}
                     for p in [*work.glob("*.csv"), work / "stage.txt"]}
            (work / "receipt.json").write_text(json.dumps(dict(
                run="host", source_sha256="host", state="host", files=files)))
            return analyze(work)["levels"][0]

        (work / "stage.txt").write_text("SM64DS 2 1 0")
        assert boot(4, 13) == 42, "courtyard exit after four reports must chainload the same level"
        first = (work / "level-03.csv").read_bytes()
        assert boot(4, 13) == 42, "a repeated exit must continue with the next action"
        assert boot(-1, 0) == 1, "one missing observation makes this a partial run"
        assert (work / "level-03.csv").read_bytes().startswith(first)
        level = result()
        assert level["reports"] == 23 and level["verdict"] == "partial"
        assert level["missing_actions"] == ["correr"]
        assert level["actions"]["correr"]["intervals"] == 0
        assert level["actions"]["correr"]["reported"] == 0
        assert [w["frames"] for w in level["actions"]["correr"]["windows"]] == [0, 0]
        assert level["actions"]["camara-izquierda"]["reported"] == 1
        assert level["actions"]["patada-salto"]["reported"] == 1

        (work / "progress.txt").unlink()
        (work / "stage.txt").write_text("SM64DS 8 1 0")
        assert boot(16, -12) == 42
        assert boot(-1, 0) == 0
        level = result()
        assert level["reports"] == 24 and level["verdict"] == "pass"
        assert level["package"]["play_sd_reads"] == 0 and level["package"]["preload_misses"] == 0
        assert b"package_play_sd_reads" in (work / "level-03.csv").read_bytes().split(b"\n")[0]
        assert level["actions"]["camara-l"]["reported"] == 1
        assert not level["missing_actions"]

        # Exits after a report advance without duplicating it. The sixth
        # loss exhausts the production budget, with all untaken names intact.
        (work / "progress.txt").unlink()
        (work / "stage.txt").write_text("SM64DS 2 2 0")
        for step, age in [(0, 95), (1, 80), (2, 80), (3, 65), (4, 55)]:
            assert boot(step, age) == 42
        assert boot(5, 2) == 42  # Moves on to level 4.
        assert boot(-1, 0) == 1   # Overall result retains level 3's partial.
        level = result()
        assert level["verdict"] == "partial" and level["reports"] == 5
        assert len(level["transitions"]) == 6 and len(level["missing_actions"]) == 19
        assert level["actions"]["patada-salto"]["attempts"] == 0
        assert level["actions"]["correr-curva"]["attempts"] == 1
        assert level["actions"]["quieto"]["reported"] == 1

        # Malformed progress must fail closed, preserving all earlier evidence.
        evidence = (work / "level-03.csv").read_bytes()
        (work / "progress.txt").write_text("2 0 corrupt")
        assert boot(-1, 0) == 1
        assert (work / "level-03.csv").read_bytes() == evidence


if __name__ == "__main__":
    test_forge_reentry()
