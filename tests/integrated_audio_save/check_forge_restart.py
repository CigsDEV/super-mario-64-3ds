"""Exercise the same two process entries as the CIA, in a disposable host SD."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory(prefix="sm64ds-forge-save-") as tmp:
    out = Path(tmp) / "sdmc:/3ds/forge.test/out"
    out.mkdir(parents=True)
    retail = Path(tmp) / "sdmc:/3ds/sm64ds/save.sav"
    retail.parent.mkdir(parents=True)
    retail.write_bytes(b"untouched")

    def launch(status, message):
        p = subprocess.run([sys.argv[1]], cwd=tmp, capture_output=True, text=True,
                           env={**os.environ, "SM64DS_SAVE_PATH": str(retail)})
        if p.returncode != status or message not in p.stdout:
            raise RuntimeError(f"{p.returncode}: {p.stdout}{p.stderr}")

    launch(0, "")
    launch(0, "three fresh slots verified")
    cart = out / "slots.bin"
    data = cart.read_bytes()
    assert len(data) == 8192
    # Exchange two valid slots including their checksums in BOTH mirrors.
    swapped = bytearray(data)
    for base in (0, 4096):
        swapped[base:base+256] = data[base+128:base+256] + data[base:base+128]
    cart.write_bytes(swapped)
    launch(1, "fresh slot contents")
    cart.write_bytes(data[:-1])
    launch(1, "menu read")
    cart.unlink()
    launch(1, "fresh slot contents")
    assert sorted(p.name for p in out.iterdir()) == ["writer-pid.txt"]
    assert retail.read_bytes() == b"untouched"
    print("PASS separate host processes, intact retail sentinel, swapped, truncated and missing cart")
