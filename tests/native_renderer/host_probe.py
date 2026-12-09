"""Run native renderer probes that emit one line per input record."""

import subprocess
import tempfile


def run_probe(executable, records):
    # Stage input before launch so a probe flushing stdout can always be drained.
    with tempfile.TemporaryFile(mode="w+", encoding="ascii") as source:
        source.write(records)
        source.seek(0)
        result = subprocess.run(
            [executable], stdin=source, stdout=subprocess.PIPE, text=True, check=True
        )

    lines = result.stdout.splitlines()
    expected = records.count("\n")
    if len(lines) != expected:
        raise AssertionError(f"{executable}: expected {expected} output lines, got {len(lines)}")
    return lines
