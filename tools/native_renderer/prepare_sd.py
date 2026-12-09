#!/usr/bin/env python3
"""Prepare the SD folder from an owner's ASMP rev0 ROM: data.sm64ds (companion data
and the native renderer banks, made by the converter) and BUILD 142's external data."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from tools.native_renderer import bank_cook, beta_data
from tools.sm64ds_packer.core import DEFAULT_NAME, convert

ROOT = bank_cook.ROOT
BANK_SOURCE = bank_cook.BANK_SOURCE
BANK_SET_SHA256 = bank_cook.BANK_SET_SHA256


def prepare(rom, output, motion_source):
    rom, output = rom.resolve(strict=True), output.resolve()
    if output.exists() or not output.is_relative_to((ROOT / 'build').resolve()):
        raise ValueError('Choose a new output folder inside build/')
    bank_cook.verify_bank_source()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent, prefix='sm64ds-sd-') as work:
        work = Path(work)
        ready = work / 'sm64ds'
        ready.mkdir()
        # The converter cooks into work/ and fails unless the set is BANK_SET_SHA256.
        convert(rom, ready / DEFAULT_NAME, work=work / 'cook')
        beta_data.prepare(rom, BANK_SOURCE, work / 'cook/author_catalog', work,
                          ready / 'build142-data.bin', motion_source)
        ready.rename(output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--rom', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path, help='new directory under build/')
    parser.add_argument('--motion-source', type=Path,
                        default=ROOT / 'build/dependencies/sm64-port-3ds',
                        help='reuse a clean checkout at the required public motion source pin')
    args = parser.parse_args()
    try:
        prepare(args.rom, args.output, args.motion_source.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'SD preparation failed: {error}\n')
    print(f'Prepared {DEFAULT_NAME} (with the verified native banks) in {args.output}')
