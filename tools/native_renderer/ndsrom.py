"""Minimal read-only Nintendo DS ROM / NARC reader and decompressors.

Stdlib-only, written from the public format documentation (GBATEK: "DS
Cartridge Header", "DS Cartridge NitroROM and NitroARC File Systems", "LZ
Decompression Functions"; the ARM9 "BLZ" backward code compression footer).
It implements only what the native bank cook reads:

    rom = NintendoDSRom(data)
    rom.files[i]                    bytes of FAT entry i (files and overlays)
    rom.filenames.idOf('a/b.bin')   file id or None
    rom.filenames.filenameOf(i)     'a/b.bin' or None
    rom.arm9, rom.arm9RamAddress    ARM9 binary as stored (maybe compressed)
    rom.arm9OverlayTable            raw 32-byte-per-entry ARM9 overlay table
    rom.loadArm9Overlays([ids])     {id: Overlay(data=decompressed, ramAddress)}
    NARC(data).files / .filenames
    decompress_lz10(data)           LZ77 type 0x10 stream (header byte 0x10)
    decompress_code(data)           backward-LZ code (ARM9 / overlay) image

Malformed input raises ValueError. Nothing is ever written back.
"""
from dataclasses import dataclass
import struct

__all__ = ['NintendoDSRom', 'NARC', 'Filenames', 'Overlay', 'decompress_lz10', 'decompress_code']

MAX_OUTPUT = 64 * 1024 * 1024
OVERLAY_COMPRESSED = 0x01000000


def _u16(data, at):
    if not 0 <= at <= len(data) - 2:
        raise ValueError('Read past end of data')
    return struct.unpack_from('<H', data, at)[0]


def _u32(data, at):
    if not 0 <= at <= len(data) - 4:
        raise ValueError('Read past end of data')
    return struct.unpack_from('<I', data, at)[0]


def _slice(data, start, end):
    if not 0 <= start <= end <= len(data):
        raise ValueError('Range outside data')
    return bytes(data[start:end])


def decompress_lz10(data):
    """Decode an LZ77 type-0x10 stream: u32 header (0x10 | size << 8), then
    groups of a flag byte (MSB first; 1 = back-reference) and 8 tokens.
    A back-reference is two bytes: length-3 in the high nibble, then a
    12-bit distance-1."""
    data = memoryview(bytes(data))
    if len(data) < 4 or data[0] != 0x10:
        raise ValueError('Not an LZ10 stream')
    size = data[1] | data[2] << 8 | data[3] << 16
    if size > MAX_OUTPUT:
        raise ValueError('LZ10 output too large')
    out = bytearray()
    src = 4
    end = len(data)
    while len(out) < size:
        if src >= end:
            raise ValueError('Truncated LZ10 stream')
        flags = data[src]
        src += 1
        for bit in range(7, -1, -1):
            if len(out) >= size:
                break
            if flags >> bit & 1:
                if src + 2 > end:
                    raise ValueError('Truncated LZ10 stream')
                first, second = data[src], data[src + 1]
                src += 2
                length = (first >> 4) + 3
                distance = ((first & 0x0F) << 8 | second) + 1
                if distance > len(out):
                    raise ValueError('LZ10 reference before start of output')
                start = len(out) - distance
                if length <= distance:
                    out += out[start:start + length]
                else:
                    for index in range(length):
                        out.append(out[start + index])
            else:
                if src >= end:
                    raise ValueError('Truncated LZ10 stream')
                out.append(data[src])
                src += 1
    del out[size:]
    return bytes(out)


def decompress_code(data):
    """Decode a backward-LZ ("BLZ") ARM9/overlay image.

    The last 8 bytes are a footer: u32 (compressed length | footer length << 24)
    and u32 growth. growth == 0 means the image is stored uncompressed. The
    compressed region is the last `compressed length` bytes (footer included)
    and is decoded from its end towards its start; bytes before it are plain.
    Tokens: a flag byte (MSB first; 1 = reference), then per token either one
    literal byte or two bytes read downwards (high byte first) holding
    length-3 in the top nibble and a 12-bit distance-3."""
    data = bytes(data)
    if len(data) < 8:
        raise ValueError('Code image too short for a compression footer')
    info, growth = struct.unpack_from('<II', data, len(data) - 8)
    if growth == 0:
        return data
    compressed, footer = info & 0xFFFFFF, info >> 24
    if footer < 8 or compressed < footer or compressed > len(data) or len(data) + growth > MAX_OUTPUT:
        raise ValueError('Invalid code compression footer')
    stop = len(data) - compressed
    out = bytearray(len(data) + growth)
    out[:stop] = data[:stop]
    src, dst = len(data) - footer, len(out)
    while src > stop:
        src -= 1
        flags = data[src]
        for bit in range(7, -1, -1):
            if src <= stop:
                break
            if flags >> bit & 1:
                if src - 2 < stop:
                    raise ValueError('Truncated code compression reference')
                high, low = data[src - 1], data[src - 2]
                src -= 2
                length = (high >> 4) + 3
                distance = ((high & 0x0F) << 8 | low) + 3
                if dst - length < stop or dst + distance - 1 >= len(out):
                    raise ValueError('Code compression reference out of range')
                for _ in range(length):
                    dst -= 1
                    out[dst] = out[dst + distance]
            else:
                if dst - 1 < stop:
                    raise ValueError('Code compression output overflow')
                src -= 1
                dst -= 1
                out[dst] = data[src]
    if dst != stop:
        raise ValueError('Code compression output size mismatch')
    return bytes(out)


class Filenames:
    """File-name table (FNT): directory main table + per-directory subtables."""

    def __init__(self, table=b''):
        self._paths = {}
        self._ids = {}
        if table:
            self._parse(memoryview(bytes(table)))

    def _parse(self, table):
        count = _u16(table, 6)
        if not 1 <= count <= 4096 or count * 8 > len(table):
            raise ValueError('Invalid FNT directory count')
        pending, visited = [(0, '')], set()
        while pending:
            index, prefix = pending.pop()
            if index in visited or index >= count:
                raise ValueError('Invalid FNT directory reference')
            visited.add(index)
            at, identity = _u32(table, index * 8), _u16(table, index * 8 + 4)
            while True:
                if at >= len(table):
                    raise ValueError('Truncated FNT subtable')
                kind = table[at]
                at += 1
                if kind == 0:
                    break
                if kind == 0x80:
                    raise ValueError('Reserved FNT entry type')
                name = _slice(table, at, at + (kind & 0x7F)).decode('latin-1')
                at += kind & 0x7F
                if kind & 0x80:
                    child = _u16(table, at)
                    at += 2
                    if child & 0xF000 != 0xF000:
                        raise ValueError('Invalid FNT subdirectory id')
                    pending.append((child & 0x0FFF, prefix + name + '/'))
                else:
                    path = prefix + name
                    self._paths[path] = identity
                    self._ids[identity] = path
                    identity += 1

    def idOf(self, path):
        return self._paths.get(path)

    def filenameOf(self, identity):
        return self._ids.get(identity)


def _fat(table, region):
    """(start, end) u32 pairs -> list of bytes slices of region."""
    if len(table) % 8:
        raise ValueError('FAT size is not a multiple of 8')
    return [_slice(region, start, end) for start, end in struct.iter_unpack('<II', table)]


@dataclass(frozen=True)
class Overlay:
    data: bytes
    ramAddress: int
    ramSize: int
    bssSize: int
    staticInitStart: int
    staticInitEnd: int
    fileID: int
    compressed: bool


class NintendoDSRom:
    """Read-only view of a NitroROM image (cartridge header, FAT, FNT, ARM9, OVT)."""

    def __init__(self, data):
        data = bytes(data)
        if len(data) < 0x160:
            raise ValueError('Data too short for a DS cartridge header')
        (arm9_offset, _, self.arm9RamAddress, arm9_size, _, _, _, _,
         fnt_offset, fnt_size, fat_offset, fat_size, ovt_offset, ovt_size) = struct.unpack_from('<14I', data, 0x20)
        self.arm9 = _slice(data, arm9_offset, arm9_offset + arm9_size)
        self.arm9OverlayTable = _slice(data, ovt_offset, ovt_offset + ovt_size)
        if len(self.arm9OverlayTable) % 32:
            raise ValueError('ARM9 overlay table size is not a multiple of 32')
        self.files = _fat(_slice(data, fat_offset, fat_offset + fat_size), data)
        self.filenames = Filenames(_slice(data, fnt_offset, fnt_offset + fnt_size))

    def loadArm9Overlays(self, ids=None):
        wanted = None if ids is None else set(ids)
        result = {}
        for row in struct.iter_unpack('<8I', self.arm9OverlayTable):
            identity, ram, ram_size, bss, sinit_start, sinit_end, file_id, packed = row
            if wanted is not None and identity not in wanted:
                continue
            if file_id >= len(self.files):
                raise ValueError('Overlay file id outside FAT')
            compressed = bool(packed & OVERLAY_COMPRESSED)
            data = self.files[file_id]
            if compressed:
                data = decompress_code(data)
            result[identity] = Overlay(data, ram, ram_size, bss, sinit_start, sinit_end, file_id, compressed)
        if wanted is not None and wanted - set(result):
            raise ValueError('Overlay id not in the ARM9 overlay table')
        return result


class NARC:
    """Read-only NitroARC: 'NARC' header, then BTAF (FAT), BTNF (FNT), GMIF (data)."""

    def __init__(self, data):
        data = memoryview(bytes(data))
        if len(data) < 16 or bytes(data[:4]) != b'NARC':
            raise ValueError('Not a NARC archive')
        at = _u16(data, 12)
        sections = {}
        for _ in range(_u16(data, 14)):
            magic, size = bytes(_slice(data, at, at + 4)), _u32(data, at + 4)
            if size < 8:
                raise ValueError('Invalid NARC section size')
            sections[magic] = (at + 8, at + size)
            at += size
        if not {b'BTAF', b'BTNF', b'GMIF'} <= set(sections):
            raise ValueError('NARC is missing a section')
        start, end = sections[b'BTAF']
        count = _u16(data, start)
        table = _slice(data, start + 4, start + 4 + count * 8)
        if start + 4 + count * 8 > end:
            raise ValueError('NARC FAT exceeds its section')
        self.files = _fat(table, _slice(data, *sections[b'GMIF']))
        self.filenames = Filenames(_slice(data, *sections[b'BTNF']))
