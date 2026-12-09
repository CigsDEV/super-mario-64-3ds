"""Bounded ROM-to-SM64DS converter, independent from GUI and game code.

GUI/automation API
------------------
convert(rom, output, progress=None, cancel=None) -> dict
    rom:      the original European SM64DS ROM (.nds, ASMP rev0).
    output:   destination ending in .sm64ds (the game reads DEFAULT_NAME,
              sdmc:/3ds/sm64ds/data.sm64ds). Written to a sibling .part file,
              verified, then atomically replaced; an existing output survives
              errors and cancellation.
    progress: callable(phase: str, done: int, total: int), called often.
              overall_percent(phase, done, total) maps it to 0..100 using PHASES.
    cancel:   threading.Event; setting it raises Cancelled before commit.
    Returns {'path', 'bytes', 'sha256', 'format', 'version', 'files',
             'native_banks', 'bank_set_sha256', 'seconds'}.
    Raises ValueError (bad ROM, cook mismatch, output problems) or Cancelled.

Package format SM64DSP3 (all integers little endian)
----------------------------------------------------
0      header, 128 bytes: HEADER = magic 'SM64DSP3', u32 version 3,
       u32 companion file count, u64 companion payload bytes, schema id[16],
       metadata sha256 hex[64], u64 native section offset, u64 native section
       bytes, u32 native bank count, u32 preload section bytes.
128    companion payload: the recipe members concatenated in manifest order
       (byte-identical to the former SM64DSP1 payload; no index, the game
       compiles the manifest).
N      native section at N = align512(128 + payload bytes), zero gap before it:
       NATIVE_HEADER (128 bytes) = magic 'SM64NAT1', u32 count, u32 record
       bytes (80), u32 alignment (512), u32 reserved 0, 8 zero bytes,
       bank-set sha256[32], sha256[32] of the record table, 32 zero bytes;
       then count NATIVE_RECORD (80 bytes) = path[32] NUL padded
       ('native/00222.nmd'), u64 absolute offset, u32 size, u32 crc32,
       sha256[32]; sorted by path; then the banks, each at the next 512-byte
       aligned offset with zero padding. The file ends at the last bank.
P      preload section at P = align512(native end), zero gap before it; the
       file ends with it. PRELOAD_HEADER (64 bytes) = magic 'SM64PRE1', u32
       version 1, u32 companion file count, u32 sound archive member index
       (0xffffffff: none), u32 sound file count S, u32 set count K, u32 ref
       count R, sha256[32] of the body. Body: S x (u32 offset inside the sound
       archive member, u32 size, u32 crc32) for the SDAT FAT files; one u16
       per companion member = index + 1 of the native bank cooked from it (0:
       none), padded to 4 bytes; K x (u32 set id, u32 first ref, u32 ref count)
       sorted by id (0xffff: common to every level, else a level id < 64); R x
       u16 refs (kind << 12 | index; kind 0 companion member, 1 native bank, 2
       sound file), padded to 4 bytes. See preload_sets() for the derivation.
The bank-set sha256 is sha256 over sorted (basename + NUL + sha256(bank)).
SM64DSP2 packages (no preload section) are rejected: re-extract.
"""
from __future__ import annotations
import base64
import hashlib
import importlib
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import threading
import time
import zlib

CHUNK = 65536
HEADER = struct.Struct('<8sIIQ16s64sQQII')
MAGIC = b'SM64DSP3'
VERSION = 3
LEGACY_MAGIC = b'SM64DSP1'
LEGACY_V2_MAGIC = b'SM64DSP2'
PRELOAD_HEADER = struct.Struct('<8sIIIIII32s')
PRELOAD_MAGIC = b'SM64PRE1'
PRELOAD_VERSION = 1
PRELOAD_MAX_BODY = 1 << 20
NO_SOUND = 0xffffffff
COMMON_SET = 0xffff
REF_MEMBER, REF_BANK, REF_SOUND = 0, 1, 2
FILES_PREFIX = 'extracted/dsd/files/'
DSD_PREFIX = 'extracted/dsd/'
SOUND_MEMBER = FILES_PREFIX + 'data/sound_data.sdat'
# Generated native banks every level draws (particles, star sparkles) and the
# dialogue font (06000.nim: preload_miss on Bob-omb's first dialogue, BUILD164/165).
COMMON_BANKS = ('00000.nim', '00001.nim', '06000.nim')
NATIVE_HEADER = struct.Struct('<8sIIII8x32s32s32x')
NATIVE_MAGIC = b'SM64NAT1'
NATIVE_RECORD = struct.Struct('<32sQII32s')
ALIGNMENT = 512
DEFAULT_NAME = 'data.sm64ds'
SCHEMA = '1f256505ddfbac65'
METADATA = '043895196e57eb8fef46fe80487dd570761f4f58db0b118da3fa350fb4125764'
# Progress phases in order, with their share of a whole conversion (percent).
PHASES = (('Checking ROM', 3), ('Creating .sm64ds', 5), ('Cooking native banks', 80),
          ('Writing native banks', 4), ('Verifying .sm64ds', 8))
assert HEADER.size == 128 and NATIVE_HEADER.size == 128 and NATIVE_RECORD.size == 80 and PRELOAD_HEADER.size == 64


class Cancelled(Exception):
    """The user cancelled before the output was committed."""


def overall_percent(phase, done, total):
    """Whole-conversion percent (0..100) for a progress callback triple."""
    start = 0
    for name, share in PHASES:
        if name == phase:
            return min(100, start + share * done // max(1, total))
        start += share
    return 0


def recipes():
    data = json.loads(zlib.decompress(Path(__file__).with_name('recipes.json.zlib').read_bytes()))
    if (data['schema_id'] != SCHEMA or data['metadata_sha256'] != METADATA or
            data['file_count'] != 2450 or data['total_bytes'] != 15686745):
        raise ValueError('Invalid bundled extraction recipes')
    return data


def bank_cook():
    """The native cooker: bundled beside this file in the converter backend
    (sm64ds/native, release cook; see bundle.py), else the repository tools
    (developer cook, needs the pinned checkouts)."""
    if __package__ and (Path(__file__).with_name('native') / 'bank_cook.py').is_file():
        return importlib.import_module(__package__ + '.native.bank_cook')
    root = str(Path(__file__).resolve().parents[2])
    if root not in sys.path:
        sys.path.insert(0, root)
    from tools.native_renderer import bank_cook as module
    return module


def align(value):
    return (value + ALIGNMENT - 1) // ALIGNMENT * ALIGNMENT


def native_offset(payload_bytes):
    return align(HEADER.size + payload_bytes)


def bank_set_sha256(banks):
    digest = hashlib.sha256()
    for name in sorted(banks):
        digest.update(name.encode('ascii') + b'\0' + hashlib.sha256(banks[name]).digest())
    return digest.hexdigest()


def pack_header(file_count, payload_bytes, schema, metadata, section_offset, section_bytes, bank_count, preload_bytes):
    return HEADER.pack(MAGIC, VERSION, file_count, payload_bytes, schema.encode('ascii'),
                       metadata.encode('ascii'), section_offset, section_bytes, bank_count, preload_bytes)


def make_ref(kind, index):
    if kind not in (REF_MEMBER, REF_BANK, REF_SOUND) or not 0 <= index < 4096:
        raise ValueError('Invalid preload reference')
    return kind << 12 | index


def sound_files(sdat):
    """SDAT FAT files: [(offset, size, crc32)] by file id, and the ids of the
    sequences, sequence archives and instrument banks (the small files every
    level may start during play; wave archives are per level)."""
    if len(sdat) < 0x40 or sdat[:4] != b'SDAT':
        raise ValueError('Invalid sound archive')
    info, fat = struct.unpack_from('<I4xI', sdat, 0x18)
    if sdat[info:info + 4] != b'INFO' or sdat[fat:fat + 4] != b'FAT ':
        raise ValueError('Invalid sound archive blocks')
    count, = struct.unpack_from('<I', sdat, fat + 8)
    files = []
    for i in range(count):
        offset, size = struct.unpack_from('<II', sdat, fat + 12 + i * 16)
        if offset + size > len(sdat):
            raise ValueError('Sound archive file outside the archive')
        files.append((offset, size, zlib.crc32(sdat[offset:offset + size]) & 0xffffffff if size else 0))
    small = set()
    records = struct.unpack_from('<8I', sdat, info + 8)
    for kind in (0, 1, 2):  # SSEQ, SSAR, SBNK records start with their FAT file id
        at = info + records[kind]
        entries, = struct.unpack_from('<I', sdat, at)
        for entry in struct.unpack_from(f'<{entries}I', sdat, at + 4):
            if entry:
                file_id = struct.unpack_from('<H', sdat, info + entry)[0]
                if file_id < count and files[file_id][1]:
                    small.add(file_id)
    return files, sorted(small)


def tsv_ids(text, path_column):
    """{path: id} of an asset catalog TSV (files.tsv: column 2, archives.tsv: column 3)."""
    out = {}
    for line in text.splitlines()[1:]:
        fields = line.split('\t')
        if len(fields) > path_column:
            out[fields[path_column]] = int(fields[0])
    return out


def member_file_ids(paths, files_tsv, archives_tsv):
    """FAT/archive file id of each companion member, or None."""
    files, archives = tsv_ids(files_tsv, 2), tsv_ids(archives_tsv, 3)
    ids = []
    for path in paths:
        if path.startswith(FILES_PREFIX):
            ids.append(files.get(path[len(FILES_PREFIX):]))
        elif path.startswith(DSD_PREFIX + 'archives/'):
            ids.append(archives.get(path[len(DSD_PREFIX):]))
        else:
            ids.append(None)
    return ids


def preload_sets(paths, bank_names, files_tsv, archives_tsv, sdat, derived):
    """Preload section content from the static level sets of the ROM.

    paths: companion members in payload order; bank_names: the native banks
    ('00222.nmd'); files_tsv/archives_tsv: the asset catalogs packed as
    members; sdat: the sound archive bytes; derived: level_sets.derive() (paths
    below extracted/dsd/files/, archive members below extracted/dsd/archives/,
    SDAT file ids). A set holds every member a level can open during play and
    its native bank, the native banks of its archive members and of the files
    its load reads (stage geometry: re-read after an eviction), and its sound
    files; the common set holds what every level shares, the levels only
    their own additions. Returns dict(sound_member, sound, bank_map, sets) for
    pack_preload().
    """
    names = sorted(bank_names)
    bank_index = {name: i for i, name in enumerate(names)}
    ids = member_file_ids(paths, files_tsv, archives_tsv)
    bank_map = [bank_index.get(f'{file_id:05d}.nmd', -1) + 1 if file_id is not None else 0 for file_id in ids]
    member_index = {path: i for i, path in enumerate(paths)}
    sound_member = member_index.get(SOUND_MEMBER)
    sound, small = sound_files(sdat) if sound_member is not None else ([], [])
    def refs_of(group, extra_sound=(), extra_banks=()):
        refs = []
        def add(ref):
            if ref not in seen:
                seen.add(ref)
                refs.append(ref)
        seen = set()
        def member(path):
            i = member_index.get(path)
            if i is None:
                raise ValueError(f'Level sets name a file the package does not have: {path}')
            return i
        for relative in sorted(group['play']):
            i = member(FILES_PREFIX + relative)
            add(make_ref(REF_MEMBER, i))
            if bank_map[i]:
                add(make_ref(REF_BANK, bank_map[i] - 1))
        for path in sorted({DSD_PREFIX + 'archives/' + r for r in group['archived']} |
                           {FILES_PREFIX + r for r in group['load']}):
            i = member(path)
            if bank_map[i]:
                add(make_ref(REF_BANK, bank_map[i] - 1))
        for name in extra_banks:
            if name in bank_index:
                add(make_ref(REF_BANK, bank_index[name]))
        for file_id in sorted(set(group['sound']) | set(extra_sound)):
            if file_id < len(sound) and sound[file_id][1]:
                add(make_ref(REF_SOUND, file_id))
        return refs
    common = refs_of(derived['common'], small, COMMON_BANKS)
    shared = set(common)
    sets = {COMMON_SET: common}
    for level, group in sorted(derived['levels'].items()):
        if not 0 <= level < 64:
            raise ValueError(f'Invalid preload level {level}')
        sets[level] = [ref for ref in refs_of(group) if ref not in shared]
    return dict(sound_member=sound_member, sound=sound, bank_map=bank_map, sets=sets)


def preload_cross_check(derived, sets, paths, bank_names, seed, misses):
    """What console recordings saw that the static sets miss: {level: [path]}.

    seed: {level: [paths below extracted/dsd/files/]} opened during the level
    (load or play): covered when the level's or the common sets list it.
    misses: {level: [unit]} logged as preload_miss on consoles (a member path
    below extracted/dsd/files/, native/NNNNN.nmd|nim or sound_data.sdat#id):
    covered when the level's or the common refs hold that unit.
    """
    member_index = {path: i for i, path in enumerate(paths)}
    bank_index = {name: i for i, name in enumerate(sorted(bank_names))}
    common = derived['common']
    out = {}
    def note(level, path):
        out.setdefault(int(level), []).append(path)
    for level, members in seed.items():
        group = derived['levels'].get(int(level), {'play': (), 'load': ()})
        known = set(common['play']) | set(common['load']) | set(group['play']) | set(group['load'])
        for path in members:
            if path not in known:
                note(level, path)
    for level, units in misses.items():
        refs = set(sets.get(COMMON_SET, ())) | set(sets.get(int(level), ()))
        for unit in units:
            if unit.startswith('native/'):
                ref = make_ref(REF_BANK, bank_index[unit[7:]]) if unit[7:] in bank_index else None
            elif unit.startswith('sound_data.sdat#'):
                ref = make_ref(REF_SOUND, int(unit.split('#', 1)[1]))
            else:
                i = member_index.get(FILES_PREFIX + unit)
                ref = None if i is None else make_ref(REF_MEMBER, i)
            if ref not in refs:
                note(level, unit)
    return out


def preload_totals(sets, member_sizes, bank_sizes, sound):
    """RAM bytes of each set: {set id: (member bytes, bank bytes, sound bytes)}."""
    banks = [bank_sizes[name] for name in sorted(bank_sizes)]
    out = {}
    for set_id, refs in sets.items():
        totals = [0, 0, 0]
        for ref in refs:
            kind, index = ref >> 12, ref & 0xfff
            totals[kind] += member_sizes[index] if kind == REF_MEMBER else banks[index] if kind == REF_BANK else sound[index][1]
        out[set_id] = tuple(totals)
    return out


def pack_preload(member_count, sound_member=None, sound=(), bank_map=None, sets=None):
    """The preload section bytes (header + body)."""
    bank_map = bank_map or [0] * member_count
    sets = sets or {}
    if len(bank_map) != member_count or (sound_member is None) != (not sound):
        raise ValueError('Invalid preload layout')
    body = b''.join(struct.pack('<III', *entry) for entry in sound)
    maps = struct.pack(f'<{member_count}H', *bank_map)
    body += maps + bytes(-len(maps) % 4)
    refs, table, first = [], b'', 0
    for set_id in sorted(sets):
        if not (0 <= set_id < 64 or set_id == COMMON_SET):
            raise ValueError('Invalid preload set id')
        table += struct.pack('<III', set_id, first, len(sets[set_id]))
        refs += sets[set_id]
        first += len(sets[set_id])
    packed = struct.pack(f'<{len(refs)}H', *refs)
    body += table + packed + bytes(-len(packed) % 4)
    if len(body) > PRELOAD_MAX_BODY:
        raise ValueError('Preload section too large')
    header = PRELOAD_HEADER.pack(PRELOAD_MAGIC, PRELOAD_VERSION, member_count,
                                 NO_SOUND if sound_member is None else sound_member, len(sound), len(sets),
                                 len(refs), hashlib.sha256(body).digest())
    return header + body


def derive_preload(output, files, banks, rom_bytes):
    """Preload section of a package being written: reads its catalogs and sound
    archive back from the companion payload (output stream); the level sets
    come from the ROM (level_sets.py). Returns (section bytes, report): report
    = {'uncovered': preload_cross_check(), 'totals': preload_totals()}.
    Console recordings (preload_seed.json) are only a cross-check."""
    offsets, at = {}, HEADER.size
    for entry in files:
        offsets[entry['path']] = (at, entry['size'])
        at += entry['size']
    def member(path):
        offset, size = offsets[path]
        output.seek(offset)
        return output.read(size)
    sdat = member(SOUND_MEMBER) if SOUND_MEMBER in offsets else b''
    paths = [e['path'] for e in files]
    derived = level_sets_module().derive(rom_bytes, rom_reader())
    content = preload_sets(paths, list(banks), member('build/assets/files.tsv').decode('utf-8'),
                           member('build/assets/archives.tsv').decode('utf-8'), sdat, derived)
    recorded = preload_seed()
    report = dict(uncovered=preload_cross_check(derived, content['sets'], paths, list(banks),
                                                recorded.get('levels', {}), recorded.get('misses', {})),
                  totals=preload_totals(content['sets'], [e['size'] for e in files],
                                        {name: len(data) for name, data in banks.items()}, content['sound']))
    return pack_preload(len(files), **content), report


def preload_seed():
    """Console recordings (tools/sm64ds_packer/preload_seed.json): files each
    level opened ('levels') and preload_miss units ('misses')."""
    path = Path(__file__).with_name('preload_seed.json')
    return json.loads(path.read_text()) if path.is_file() else {}


def level_sets_module():
    """Static level sets (level_sets.py beside this file, bundled or not)."""
    if __package__:
        return importlib.import_module(__package__ + '.level_sets')
    here = str(Path(__file__).resolve().parent)
    if here not in sys.path:
        sys.path.insert(0, here)
    return importlib.import_module('level_sets')


def rom_reader():
    """ndsrom (stdlib-only ROM/NARC reader): bundled in sm64ds/native, else the repository's."""
    if __package__ and (Path(__file__).with_name('native') / 'ndsrom.py').is_file():
        return importlib.import_module(__package__ + '.native.ndsrom')
    root = str(Path(__file__).resolve().parents[2])
    if root not in sys.path:
        sys.path.insert(0, root)
    from tools.native_renderer import ndsrom as module
    return module


def read_preload(stream, offset, size, member_count):
    """Parse and check a preload section; returns its fields."""
    stream.seek(offset)
    raw = stream.read(size)
    if len(raw) != size or size < PRELOAD_HEADER.size:
        raise ValueError('Truncated preload section')
    magic, version, members, sound_member, sounds, set_count, ref_count, digest = PRELOAD_HEADER.unpack_from(raw)
    body = raw[PRELOAD_HEADER.size:]
    if (magic != PRELOAD_MAGIC or version != PRELOAD_VERSION or members != member_count or
            hashlib.sha256(body).digest() != digest):
        raise ValueError('Invalid preload section')
    at = sounds * 12
    sound = [struct.unpack_from('<III', body, i * 12) for i in range(sounds)]
    bank_map = list(struct.unpack_from(f'<{members}H', body, at))
    at += members * 2 + (-members * 2) % 4
    sets, table = {}, [struct.unpack_from('<III', body, at + i * 12) for i in range(set_count)]
    at += set_count * 12
    refs = struct.unpack_from(f'<{ref_count}H', body, at)
    if at + ref_count * 2 + (-ref_count * 2) % 4 != len(body):
        raise ValueError('Preload section size mismatch')
    for set_id, first, count in table:
        sets[set_id] = list(refs[first:first + count])
    return dict(sound_member=None if sound_member == NO_SOUND else sound_member, sound=sound,
                bank_map=bank_map, sets=sets)


def append_native(output, section_offset, banks, progress=None, check=None):
    """Write the native section of {basename: bytes} at section_offset; return its byte size."""
    progress = progress or (lambda phase, done, total: None)
    check = check or (lambda: None)
    names = sorted(banks)
    if not names or len(names) > 4096:
        raise ValueError('Invalid native bank count')
    at = align(section_offset + NATIVE_HEADER.size + len(names) * NATIVE_RECORD.size)
    records, places = [], []
    for name in names:
        path = ('native/' + name).encode('ascii')
        data = banks[name]
        if len(path) >= 32 or not data:
            raise ValueError(f'Invalid native bank {name}')
        records.append(NATIVE_RECORD.pack(path, at, len(data), zlib.crc32(data) & 0xffffffff,
                                          hashlib.sha256(data).digest()))
        places.append(at)
        at = align(at + len(data))
    end = places[-1] + len(banks[names[-1]])
    table = b''.join(records)
    output.seek(section_offset)
    output.write(NATIVE_HEADER.pack(NATIVE_MAGIC, len(names), NATIVE_RECORD.size, ALIGNMENT, 0,
                                    bytes.fromhex(bank_set_sha256(banks)), hashlib.sha256(table).digest()))
    output.write(table)
    total, done = end - section_offset, 0
    for name, place in zip(names, places):
        check()
        output.write(bytes(place - output.tell()))
        output.write(banks[name])
        done = output.tell() - section_offset
        progress('Writing native banks', done, total)
    return end - section_offset


def append_preload(output, native_end, preload):
    """Write the preload section after the native section; return its byte size."""
    offset = align(native_end)
    output.seek(native_end)
    output.write(bytes(offset - native_end))
    output.write(preload)
    return len(preload)


def write_package(destination, members, banks, schema=SCHEMA, metadata=METADATA, preload=None):
    """Write a package from in-memory companion members (list of bytes) and banks.

    preload: pack_preload() bytes (default: no sound files, no bank map, no sets).
    Small/synthetic packages and tooling; convert() streams the ROM instead.
    """
    payload = sum(len(member) for member in members)
    section = native_offset(payload)
    preload = pack_preload(len(members)) if preload is None else preload
    with Path(destination).open('w+b') as output:
        output.write(bytes(HEADER.size))
        for member in members:
            output.write(member)
        output.write(bytes(section - output.tell()))
        size = append_native(output, section, banks)
        preload_bytes = append_preload(output, section + size, preload)
        output.seek(0)
        output.write(pack_header(len(members), payload, schema, metadata, section, size, len(banks), preload_bytes))


def read_native_index(stream, file_size=None):
    """Parse and check header + native index. Returns (header fields dict, records list)."""
    stream.seek(0)
    raw = stream.read(HEADER.size)
    if len(raw) != HEADER.size:
        raise ValueError('Truncated .sm64ds header')
    if raw[:8] in (LEGACY_MAGIC, LEGACY_V2_MAGIC):
        raise ValueError(f'Old .sm64ds format ({raw[:8].decode()}); re-extract it with the current converter')
    magic, version, count, payload, schema, metadata, section, size, banks, preload_bytes = HEADER.unpack(raw)
    if (magic != MAGIC or version != VERSION or section != native_offset(payload) or
            not PRELOAD_HEADER.size <= preload_bytes <= PRELOAD_HEADER.size + PRELOAD_MAX_BODY):
        raise ValueError('Incompatible .sm64ds header')
    preload_offset = align(section + size)
    if file_size is not None and preload_offset + preload_bytes != file_size:
        raise ValueError('Incorrect .sm64ds size')
    stream.seek(section)
    nat = stream.read(NATIVE_HEADER.size)
    if len(nat) != NATIVE_HEADER.size:
        raise ValueError('Truncated native section')
    n_magic, n_count, record_bytes, alignment, n_reserved, set_sha, table_sha = NATIVE_HEADER.unpack(nat)
    if (n_magic != NATIVE_MAGIC or n_count != banks or record_bytes != NATIVE_RECORD.size or
            alignment != ALIGNMENT or n_reserved or nat[24:32] != bytes(8) or nat[96:] != bytes(32)):
        raise ValueError('Invalid native section header')
    table = stream.read(n_count * NATIVE_RECORD.size)
    if len(table) != n_count * NATIVE_RECORD.size or hashlib.sha256(table).digest() != table_sha:
        raise ValueError('Damaged native index')
    records, at, previous = [], align(section + NATIVE_HEADER.size + len(table)), b''
    digest = hashlib.sha256()
    for i in range(n_count):
        path, offset, length, crc, sha = NATIVE_RECORD.unpack_from(table, i * NATIVE_RECORD.size)
        name = path.rstrip(b'\0')
        if (not name.startswith(b'native/') or b'\0' in name or name <= previous or
                offset != at or not length):
            raise ValueError('Invalid native index record')
        previous = name
        digest.update(name[7:] + b'\0' + sha)
        records.append(dict(path=name.decode('ascii'), offset=offset, size=length, crc32=crc, sha256=sha.hex()))
        at = align(offset + length)
    if records and records[-1]['offset'] + records[-1]['size'] != section + size:
        raise ValueError('Native section size mismatch')
    if digest.digest() != set_sha:
        raise ValueError('Native index does not match its bank-set id')
    preload = read_preload(stream, preload_offset, preload_bytes, count)
    return dict(file_count=count, payload_bytes=payload, schema_id=schema.decode('ascii'),
                metadata_sha256=metadata.decode('ascii'), native_offset=section, native_bytes=size,
                native_count=banks, bank_set_sha256=set_sha.hex(), preload_offset=preload_offset,
                preload_bytes=preload_bytes, preload=preload), records


def verify_package(path, members, expected_set=None, progress=None, check=None):
    """Read the whole package back: every companion member and bank, then the file sha256.

    members: manifest entries ({'size','crc32','sha256'}) in payload order.
    """
    progress = progress or (lambda phase, done, total: None)
    check = check or (lambda: None)
    path = Path(path)
    size = path.stat().st_size
    whole = hashlib.sha256()
    with path.open('rb') as stream:
        info, records = read_native_index(stream, size)
        if info['file_count'] != len(members) or info['payload_bytes'] != sum(m['size'] for m in members):
            raise ValueError('Companion layout mismatch')
        if expected_set is not None and info['bank_set_sha256'] != expected_set:
            raise ValueError('Native banks differ from the set this game build expects; re-convert with the current converter')
        stream.seek(0)
        done = 0

        def take(amount, zeros=False):
            nonlocal done
            crc, digest = 0, hashlib.sha256()
            while amount:
                check()
                block = stream.read(min(CHUNK, amount))
                if not block:
                    raise ValueError('Output verification found a truncated file')
                if zeros and block.count(0) != len(block):
                    raise ValueError('Non-zero padding in output')
                whole.update(block)
                crc = zlib.crc32(block, crc)
                digest.update(block)
                amount -= len(block)
                done += len(block)
                progress('Verifying .sm64ds', done, size)
            return crc & 0xffffffff, digest.hexdigest()

        take(HEADER.size)
        for entry in members:
            if take(entry['size']) != (entry['crc32'], entry['sha256']):
                raise ValueError('Output verification failed')
        take(info['native_offset'] - stream.tell(), zeros=True)
        take(NATIVE_HEADER.size + len(records) * NATIVE_RECORD.size)
        for record in records:
            take(record['offset'] - stream.tell(), zeros=True)
            if take(record['size']) != (record['crc32'], record['sha256']):
                raise ValueError('Native bank verification failed: ' + record['path'])
        take(info['preload_offset'] - stream.tell(), zeros=True)
        take(info['preload_bytes'])
        if stream.read(1):
            raise ValueError('Unexpected bytes after output payload')
    return whole.hexdigest(), info, records


def convert(source, destination, progress=None, cancel=None, *, work=None):
    """Validate ROM, write sibling temporary, cook and verify all output, then atomic replace.

    Existing output is retained on cancellation or errors. The caller must ask
    before replacing an existing output. The input must never be the output.
    work: optional directory that keeps the cook's intermediate files (reports).
    Without it the cook uses a temporary directory, removed afterwards: next to
    the output in a release (bundled) cook, below the repository's build/ in a
    developer cook (its modules only write there).
    """
    started = time.monotonic()
    source, destination = Path(source), Path(destination)
    progress = progress or (lambda phase, done, total: None)
    cancel = cancel or threading.Event()
    def check():
        if cancel.is_set():
            raise Cancelled('Conversion cancelled')
    check()
    if source.resolve() == destination.resolve() or (destination.exists() and os.path.samefile(source, destination)):
        raise ValueError('The output must be different from the ROM')
    if source.suffix.lower() != '.nds':
        raise ValueError('Choose a Nintendo DS ROM (.nds)')
    if destination.suffix.lower() != '.sm64ds':
        raise ValueError('The output must end in .sm64ds')
    manifest = recipes()
    cooker = bank_cook()
    temporary = None
    with source.open('rb') as rom:
        size = os.fstat(rom.fileno()).st_size
        if size != manifest['rom']['bytes']:
            raise ValueError('Unsupported ROM size. Use the original European SM64DS ROM (ASMP, revision 0).')
        digest, sha256, crc = hashlib.sha1(), hashlib.sha256(), 0
        done = 0
        while True:
            check()
            block = rom.read(CHUNK)
            if not block:
                break
            digest.update(block)
            sha256.update(block)
            crc = zlib.crc32(block, crc)
            done += len(block)
            progress('Checking ROM', done, size)
        if (digest.hexdigest() != manifest['rom']['sha1'] or
                sha256.hexdigest() != manifest['rom']['sha256'] or
                f'{crc & 0xffffffff:08x}' != manifest['rom']['crc32']):
            raise ValueError('Unsupported or damaged ROM. Use the original European SM64DS ROM (ASMP, revision 0).')
        check()
        descriptor, name = tempfile.mkstemp(prefix='.' + destination.name + '.', suffix='.part', dir=destination.parent)
        temporary = Path(name)
        try:
            with os.fdopen(descriptor, 'w+b') as output:
                output.write(bytes(HEADER.size))
                done = 0
                for entry in manifest['files']:
                    check()
                    generated = base64.b64decode(entry['generated'], validate=True) if 'generated' in entry else None
                    if generated is None:
                        rom.seek(entry['offset'])
                    remaining, offset, crc = entry['size'], 0, 0
                    file_digest = hashlib.sha256()
                    while remaining:
                        check()
                        block = generated[offset:offset + min(CHUNK, remaining)] if generated is not None else rom.read(min(CHUNK, remaining))
                        if not block:
                            raise ValueError('ROM became truncated while reading')
                        output.write(block)
                        crc = zlib.crc32(block, crc)
                        file_digest.update(block)
                        remaining -= len(block)
                        offset += len(block)
                        done += len(block)
                        progress('Creating .sm64ds', done, manifest['total_bytes'])
                    if crc & 0xffffffff != entry['crc32'] or file_digest.hexdigest() != entry['sha256']:
                        raise ValueError('ROM changed or output recipe mismatch: ' + entry['path'])
                output.flush()
                if cooker.RELEASE:
                    scratch_parent = destination.parent
                else:  # developer cook tools only write below the repository's ignored build/
                    scratch_parent = cooker.ROOT / 'build'
                    scratch_parent.mkdir(exist_ok=True)
                with tempfile.TemporaryDirectory(prefix='.sm64ds-cook-', dir=scratch_parent,
                                                 ignore_cleanup_errors=True) as scratch:
                    try:
                        banks = cooker.cook(source, temporary, HEADER.size, manifest['files'],
                                            Path(work) if work is not None else Path(scratch),
                                            lambda d, t: progress('Cooking native banks', d, t), cancel)
                    except cooker.CookCancelled as error:
                        raise Cancelled(str(error)) from None
                check()
                section = native_offset(manifest['total_bytes'])
                output.seek(HEADER.size + manifest['total_bytes'])
                output.write(bytes(section - output.tell()))
                section_bytes = append_native(output, section, banks, progress, check)
                bank_count = len(banks)
                rom.seek(0)
                preload, preload_report = derive_preload(output, manifest['files'], banks, rom.read())
                if preload_report['uncovered']:
                    raise ValueError('Static level sets miss files consoles opened: ' +
                                     json.dumps(preload_report['uncovered'], sort_keys=True))
                del banks
                preload_bytes = append_preload(output, section + section_bytes, preload)
                output.seek(0)
                output.write(pack_header(manifest['file_count'], manifest['total_bytes'], SCHEMA, METADATA,
                                         section, section_bytes, bank_count, preload_bytes))
                output.flush()
                os.fsync(output.fileno())
            file_sha, info, _ = verify_package(temporary, manifest['files'], cooker.BANK_SET_SHA256, progress, check)
            check()
            os.replace(temporary, destination)
            temporary = None
            # Directory sync is best effort on filesystems that do not support it.
            # macOS native GUI can stall opening an SD/save-picker directory after
            # commit. File fsync+atomic replacement are already complete here.
            if os.name == 'posix' and sys.platform != 'darwin':
                try:
                    directory = os.open(destination.parent, os.O_RDONLY)
                    try:
                        os.fsync(directory)
                    finally:
                        os.close(directory)
                except OSError:
                    pass
        finally:
            if temporary is not None:
                temporary.unlink(missing_ok=True)
    return {'path': str(destination), 'bytes': info['preload_offset'] + info['preload_bytes'], 'sha256': file_sha,
            'format': MAGIC.decode('ascii'), 'version': VERSION, 'files': manifest['file_count'],
            'native_banks': info['native_count'], 'bank_set_sha256': info['bank_set_sha256'],
            'seconds': round(time.monotonic() - started, 1),
            'preload_kib': {('common' if set_id == COMMON_SET else str(set_id)): sum(t) // 1024
                            for set_id, t in sorted(preload_report['totals'].items())}}


def main(argv=None):
    """Command line; progress on stderr, the convert() result as JSON on stdout."""
    import argparse
    parser = argparse.ArgumentParser(description='Convert the European SM64DS ROM into one ' + DEFAULT_NAME)
    parser.add_argument('--rom', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args(argv)
    if args.output.exists():
        parser.error('refusing to replace an existing output; choose a new filename')
    def report(phase, done, total, last=[None, -1]):
        percent = overall_percent(phase, done, total)
        if (phase, percent) != tuple(last):
            last[:] = [phase, percent]
            print(f'{percent:3d}% {phase}', file=sys.stderr, flush=True)
    try:
        print(json.dumps(convert(args.rom, args.output, report), indent=2))
    except (OSError, ValueError, Cancelled) as error:
        parser.exit(1, f'Conversion failed: {error}\n')
    return 0


if __name__ == '__main__':
    sys.exit(main())
