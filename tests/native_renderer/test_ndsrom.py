"""Stdlib ROM/NARC reader and decompressors used by the native bank cook.

Synthetic cases always run. With ndspy installed (developer venv, never
bundled) its compressors/readers are used as an oracle on synthetic data. With
the private supported ROM (SM64DS_ROM, else the ignored build/roms/europe.nds)
every FAT member, NARC, LZ10 member, the ARM9 image and every overlay are
compared against ndspy. No ROM data is stored in the repository.
"""
import importlib.util
import os
from pathlib import Path
import random
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from native_renderer.ndsrom import NARC, NintendoDSRom, decompress_code, decompress_lz10  # noqa: E402

HAS_NDSPY = importlib.util.find_spec('ndspy') is not None
ROM = Path(os.environ.get('SM64DS_ROM', ROOT / 'build/roms/europe.nds'))


def blz_encode(plain, prefix=b''):
    """Test-only greedy backward-LZ encoder (no padding, 8-byte footer)."""
    stream, pos, tokens = [], len(plain), []
    while pos > 0:
        best = (0, 0)
        for distance in range(3, min(0x1002, len(plain) - pos) + 1):
            length = 0
            while (length < 18 and pos - 1 - length >= 0
                   and plain[pos - 1 - length] == plain[pos - 1 - length + distance]):
                length += 1
            if length > best[0]:
                best = (length, distance)
        if best[0] >= 3:
            length, distance = best
            value = (length - 3) << 12 | (distance - 3)
            tokens.append((True, [value >> 8, value & 0xFF]))
            pos -= length
        else:
            tokens.append((False, [plain[pos - 1]]))
            pos -= 1
    for at in range(0, len(tokens), 8):
        group = tokens[at:at + 8]
        stream.append(sum(0x80 >> i for i, (ref, _) in enumerate(group) if ref))
        for _, payload in group:
            stream.extend(payload)
    body = bytes(reversed(stream))
    growth = len(plain) - len(body) - 8
    assert growth > 0, 'test input must be compressible'
    return prefix + body + struct.pack('<II', (len(body) + 8) | 8 << 24, growth)


def fnt(tree):
    """FNT bytes for {'name': None (file) | {subtree}}; returns (table, ordered paths)."""
    dirs, paths = [], []

    def visit(node, prefix):
        index = len(dirs)
        dirs.append(None)
        files = [k for k, v in node.items() if v is None]
        subs = [k for k, v in node.items() if v is not None]
        first = len(paths)
        paths.extend(prefix + name for name in files)
        children = [(name, visit(node[name], prefix + name + '/')) for name in subs]
        entries = b''.join(bytes([len(n)]) + n.encode() for n in files)
        entries += b''.join(bytes([0x80 | len(n)]) + n.encode() + struct.pack('<H', 0xF000 | c) for n, c in children)
        dirs[index] = (first, entries + b'\0')
        return index

    visit(tree, '')
    table = bytearray(8 * len(dirs))
    for index, (first, sub) in enumerate(dirs):
        struct.pack_into('<IHH', table, index * 8, len(table), first, len(dirs) if index == 0 else 0xF000)
        table += sub
    return bytes(table), paths


def narc(members, tree):
    table, _ = fnt(tree)
    fat, data = b'', b''
    for member in members:
        fat += struct.pack('<II', len(data), len(data) + len(member))
        data += member + b'\xff' * (-len(member) % 4)
    btaf = b'BTAF' + struct.pack('<IHH', 12 + len(fat), len(members), 0) + fat
    btnf = b'BTNF' + struct.pack('<I', 8 + len(table)) + table
    gmif = b'GMIF' + struct.pack('<I', 8 + len(data)) + data
    body = btaf + btnf + gmif
    return b'NARC' + struct.pack('<HHIHH', 0xFFFE, 0x100, 16 + len(body), 16, 3) + body


class Lz10Tests(unittest.TestCase):
    def test_literals_and_overlapping_reference(self):
        self.assertEqual(decompress_lz10(b'\x10\x04\0\0\x00abcd'), b'abcd')
        self.assertEqual(decompress_lz10(b'\x10\x06\0\0\x40a\x20\x00'), b'aaaaaa')
        # 'ab' then copy 4 from distance 2; output is cut at the declared size.
        self.assertEqual(decompress_lz10(b'\x10\x05\0\0\x20ab\x10\x01'), b'ababa')
        self.assertIsInstance(decompress_lz10(bytearray(b'\x10\x01\0\0\x00z')), bytes)

    def test_malformed_streams_raise_value_error(self):
        for bad in [b'', b'\x11\x01\0\0\x00a', b'\x10\x04\0\0', b'\x10\x04\0\0\x00ab',
                    b'\x10\x04\0\0\x80\x00', b'\x10\x04\0\0\x40a\x20\x01']:
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                decompress_lz10(bad)

    @unittest.skipUnless(HAS_NDSPY, 'ndspy oracle is not installed')
    def test_random_against_ndspy(self):
        import ndspy.lz10
        rng = random.Random(0x4C5A3130)
        for _ in range(60):
            alphabet = rng.randbytes(rng.randrange(1, 12))
            plain = bytes(rng.choice(alphabet) for _ in range(rng.randrange(0, 3000)))
            packed = ndspy.lz10.compress(plain)
            self.assertEqual(decompress_lz10(packed), plain)
            self.assertEqual(decompress_lz10(packed), bytes(ndspy.lz10.decompress(packed)))


class CodeCompressionTests(unittest.TestCase):
    def test_round_trip_with_plain_prefix(self):
        rng = random.Random(0x424C5A)
        for _ in range(30):
            plain = bytes(rng.choice(b'ab\x00') for _ in range(rng.randrange(300, 1500)))
            prefix = rng.randbytes(rng.randrange(0, 64))
            self.assertEqual(decompress_code(blz_encode(plain, prefix)), prefix + plain)

    def test_uncompressed_image_passes_through(self):
        image = bytes(range(64)) + b'\0' * 8
        self.assertEqual(decompress_code(image), image)

    def test_malformed_footer_or_stream_raises_value_error(self):
        good = blz_encode(b'abc' * 40)
        info, growth = struct.unpack_from('<II', good, len(good) - 8)
        for bad in [b'\0' * 7, good[:-8] + struct.pack('<II', (info & 0xFFFFFF) | 4 << 24, growth),
                    good[:-8] + struct.pack('<II', len(good) + 1 | 8 << 24, growth),
                    good[:-8] + struct.pack('<II', info, growth + 1), good[:-8] + struct.pack('<II', info, growth - 1)]:
            with self.subTest(bad=bad[-8:]), self.assertRaises(ValueError):
                decompress_code(bad)

    @unittest.skipUnless(HAS_NDSPY, 'ndspy oracle is not installed')
    def test_random_against_ndspy(self):
        import ndspy.codeCompression
        rng = random.Random(0x434F4445)
        for _ in range(25):
            alphabet = rng.randbytes(rng.randrange(1, 6))
            plain = bytes(rng.choice(alphabet) for _ in range(rng.randrange(400, 4000)))
            packed = ndspy.codeCompression.compress(plain)
            expected = bytes(ndspy.codeCompression.decompress(packed))
            self.assertEqual(decompress_code(packed), expected)
            self.assertEqual(expected, plain)
            ours = blz_encode(plain)
            self.assertEqual(bytes(ndspy.codeCompression.decompress(ours)), decompress_code(ours))


class ContainerTests(unittest.TestCase):
    TREE = {'a.bin': None, 'data': {'x.bmd': None, 'deep': {'y': None}}, 'b.bin': None}

    def test_filename_table_paths_and_ids(self):
        archive = NARC(narc([b'A', b'BB', b'X', b'Y'], self.TREE))
        self.assertEqual(archive.files, [b'A', b'BB', b'X', b'Y'])
        _, paths = fnt(self.TREE)
        self.assertEqual(paths, ['a.bin', 'b.bin', 'data/x.bmd', 'data/deep/y'])
        for identity, path in enumerate(paths):
            self.assertEqual(archive.filenames.filenameOf(identity), path)
            self.assertEqual(archive.filenames.idOf(path), identity)
        for missing in ['', '/a.bin', 'data', 'data/', 'A.BIN', 'nope']:
            self.assertIsNone(archive.filenames.idOf(missing))
        self.assertIsNone(archive.filenames.filenameOf(4))

    def test_nameless_archive(self):
        table = struct.pack('<IHH', 4, 0, 1)
        btaf = b'BTAF' + struct.pack('<IHHII', 20, 1, 0, 0, 3)
        body = btaf + b'BTNF' + struct.pack('<I', 16) + table + b'GMIF' + struct.pack('<I', 12) + b'abc\xff'
        archive = NARC(b'NARC' + struct.pack('<HHIHH', 0xFFFE, 0x100, 16 + len(body), 16, 3) + body)
        self.assertEqual((archive.files, archive.filenames.filenameOf(0)), ([b'abc'], None))

    def test_malformed_archives_raise_value_error(self):
        good = narc([b'A'], {'a': None})
        for bad in [b'', b'NARX' + good[4:], good[:-1][:40], good[:20]]:
            with self.subTest(size=len(bad)), self.assertRaises(ValueError):
                NARC(bad)

    def test_rom_header_fat_fnt_and_overlays(self):
        table, _ = fnt({'f.bin': None})
        overlay_plain = b'OVLY' * 64
        overlay = blz_encode(overlay_plain)
        arm9 = bytes(range(32))
        image = bytearray(0x200)
        layout = {}
        for name, blob in [('arm9', arm9), ('fnt', table), ('file', b'hello'), ('ov', overlay)]:
            layout[name] = (len(image), len(blob))
            image += blob + b'\0' * (-len(blob) % 4)
        fat = struct.pack('<4I', layout['file'][0], sum(layout['file']), layout['ov'][0], sum(layout['ov']))
        ovt = struct.pack('<8I', 0, 0x02100000, len(overlay_plain), 0, 0, 0, 1, len(overlay) | 0x01000000)
        layout['fat'], layout['ovt'] = (len(image), len(fat)), (len(image) + len(fat), len(ovt))
        image += fat + ovt
        struct.pack_into('<4I', image, 0x20, layout['arm9'][0], 0x02000800, 0x02000000, len(arm9))
        struct.pack_into('<6I', image, 0x40, *layout['fnt'], *layout['fat'], *layout['ovt'])
        rom = NintendoDSRom(bytes(image))
        self.assertEqual((rom.arm9, rom.arm9RamAddress, rom.arm9OverlayTable), (arm9, 0x02000000, ovt))
        self.assertEqual((rom.files, rom.filenames.idOf('f.bin'), rom.filenames.filenameOf(0)),
                         ([b'hello', overlay], 0, 'f.bin'))
        loaded = rom.loadArm9Overlays([0])
        self.assertEqual((loaded[0].data, loaded[0].ramAddress, loaded[0].compressed), (overlay_plain, 0x02100000, True))
        with self.assertRaises(ValueError):
            rom.loadArm9Overlays([1])
        with self.assertRaises(ValueError):
            NintendoDSRom(bytes(image[:0x100]))


@unittest.skipUnless(HAS_NDSPY and ROM.is_file(), 'needs the ndspy oracle and the private supported ROM')
class RomAgainstNdspyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        import ndspy.rom
        raw = ROM.read_bytes()
        cls.ours, cls.oracle = NintendoDSRom(raw), ndspy.rom.NintendoDSRom(raw)

    def test_files_names_arm9_and_overlays(self):
        import ndspy.codeCompression
        ours, oracle = self.ours, self.oracle
        self.assertEqual(ours.files, [bytes(f) for f in oracle.files])
        self.assertEqual((ours.arm9, ours.arm9RamAddress, ours.arm9OverlayTable),
                         (bytes(oracle.arm9), oracle.arm9RamAddress, bytes(oracle.arm9OverlayTable)))
        for identity in range(len(oracle.files) + 2):
            name = oracle.filenames.filenameOf(identity)
            self.assertEqual(ours.filenames.filenameOf(identity), name)
            if name:
                self.assertEqual(ours.filenames.idOf(name), oracle.filenames.idOf(name))
        self.assertEqual(decompress_code(ours.arm9), bytes(ndspy.codeCompression.decompress(oracle.arm9)))
        mine, theirs = ours.loadArm9Overlays(), oracle.loadArm9Overlays()
        self.assertEqual(sorted(mine), sorted(theirs))
        for identity, overlay in theirs.items():
            self.assertEqual((mine[identity].data, mine[identity].ramAddress), (bytes(overlay.data), overlay.ramAddress))

    def test_narc_and_lz10_members(self):
        import ndspy.lz10
        import ndspy.narc
        counts = dict(narc=0, lz10=0)

        def check_lz(packed):
            if packed.startswith(b'LZ77') and len(packed) > 8 and packed[4] == 0x10:
                self.assertEqual(decompress_lz10(packed[4:]), bytes(ndspy.lz10.decompress(packed[4:])))
                counts['lz10'] += 1

        for packed in map(bytes, self.oracle.files):
            check_lz(packed)
            if packed.startswith(b'NARC'):
                mine, theirs = NARC(packed), ndspy.narc.NARC(packed)
                self.assertEqual(mine.files, [bytes(f) for f in theirs.files])
                for identity in range(len(theirs.files) + 1):
                    self.assertEqual(mine.filenames.filenameOf(identity), theirs.filenames.filenameOf(identity))
                for member in theirs.files:
                    check_lz(bytes(member))
                counts['narc'] += 1
        self.assertGreater(counts['narc'], 0)
        self.assertGreater(counts['lz10'], 0)


if __name__ == '__main__':
    unittest.main()
