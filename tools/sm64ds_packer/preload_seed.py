#!/usr/bin/env python3
"""Console recordings (preload_seed.json) from console logs.

The preload sets of data.sm64ds are derived statically from the ROM
(level_sets.py); these recordings only cross-check them (core.convert()
refuses sets that miss any). It merges, per level:
  "Level files level=N ... ids=a,b,c"   files a level load read (hal/fs.cpp),
                                        into 'levels' (paths relative to
                                        extracted/dsd/files/)
  "preload_miss level=N path=P bytes=B" package reads during play that the
                                        preload missed (packed_preload.hpp),
                                        into 'misses' as logged (files/ prefix
                                        removed; native/NNNNN.nmd|nim and
                                        sound_data.sdat#id kept)
ROM file names only, no data.

  python3 tools/sm64ds_packer/preload_seed.py --package data.sm64ds LOG [LOG ...]

--package reads build/assets/files.tsv from an SM64DSP2/3 package to name ids.
"""
import argparse
import json
from pathlib import Path
import re

SEED = Path(__file__).with_name('preload_seed.json')
FILES = re.compile(r'Level files level=(\d+) loaded=\d+ preloaded=\d+ ids=([0-9,]*)')
MISS = re.compile(r'preload_miss level=(\d+) path=(\S+) bytes=\d+')
PER_LEVEL = 160


def catalog(package):
    """{file id: path} from the package's files.tsv member (the first members are build/assets/*)."""
    with open(package, 'rb') as stream:
        header = stream.read(128)
        if header[:7] != b'SM64DSP':
            raise SystemExit('Not an .sm64ds package')
        stream.seek(128)
        # Manifest order: archives.tsv, files.tsv, ... (sorted); sizes come from their TSV text.
        text = stream.read(1 << 20)
    marker = text.find(b'file_id\thex_id\tpath')
    end = text.find(b'handle\thex_handle', marker)
    if marker < 0 or end < 0:
        raise SystemExit('files.tsv not found in the package')
    out = {}
    for line in text[marker:end].decode('utf-8').splitlines()[1:]:
        fields = line.split('\t')
        if len(fields) > 2 and fields[0].isdigit():
            out[int(fields[0])] = fields[2]
    return out


def merge(seed, misses, logs, names):
    for log in logs:
        for line in Path(log).read_text(errors='replace').splitlines():
            if m := FILES.search(line):
                level, entries = m[1], [names[int(i)] for i in m[2].split(',') if i and int(i) in names]
            elif m := MISS.search(line):
                path = m[2][len('files/'):] if m[2].startswith('files/') else m[2]
                listed = misses.setdefault(str(int(m[1])), [])
                if path not in listed:
                    listed.append(path)
                continue
            else:
                continue
            listed = seed.setdefault(str(int(level)), [])
            for entry in entries:
                if entry not in listed and len(listed) < PER_LEVEL:
                    listed.append(entry)
    return seed


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--package', required=True, type=Path)
    parser.add_argument('logs', nargs='+', type=Path)
    args = parser.parse_args()
    current = json.loads(SEED.read_text()) if SEED.is_file() else {'levels': {}}
    misses = current.setdefault('misses', {})
    levels = merge(current['levels'], misses, args.logs, catalog(args.package))
    current['levels'] = {k: levels[k] for k in sorted(levels, key=int)}
    current['misses'] = {k: misses[k] for k in sorted(misses, key=int)}
    SEED.write_text(json.dumps(current, indent=1) + '\n')
    print(f'{SEED.name}: {len(levels)} levels, {sum(map(len, levels.values()))} files')


if __name__ == '__main__':
    main()
