#!/usr/bin/env python3
"""Private ROM fixture tests; no ROM bytes or output packaged with utility."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import tempfile
import threading
import unittest
from core import (COMMON_SET, HEADER, PHASES, Cancelled, align, bank_cook, convert, read_native_index, recipes,
                  verify_package)


class ConversionTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary.name)
        self.output = self.directory / 'Mário file.sm64ds'
    def tearDown(self):
        self.temporary.cleanup()
    def test_canonical_output(self):
        manifest = recipes()
        result = convert(ROM, self.output)
        cook = bank_cook()
        self.assertEqual(result['bytes'], self.output.stat().st_size)
        self.assertEqual((result['native_banks'], result['bank_set_sha256']), (cook.BANK_COUNT, cook.BANK_SET_SHA256))
        self.assertEqual(verify_package(self.output, manifest['files'], cook.BANK_SET_SHA256)[0], result['sha256'])
        with self.output.open('rb') as archive:
            magic, version, count, total, schema, metadata, offset, size, banks, preload = HEADER.unpack(archive.read(128))
            self.assertEqual((magic, version, count, total, banks), (b'SM64DSP3', 3, 2450, 15686745, 542))
            self.assertEqual(align(offset + size) + preload, result['bytes'])
            info, _ = read_native_index(archive, result['bytes'])
            sets = info['preload']['sets']
            self.assertIn(COMMON_SET, sets)
            self.assertEqual(set(sets), set(range(52)) | {COMMON_SET})  # every level, statically
            self.assertEqual(sum(1 for m in info['preload']['bank_map'] if m), 506)
            # Static sets cover every console recording (convert() refuses
            # otherwise) and fit the Old 3DS budget (10 MiB) with margin.
            self.assertLessEqual(max(kib + result['preload_kib']['common'] for name, kib in
                                     result['preload_kib'].items() if name != 'common'), 9 * 1024 + 768)
            archive.seek(128)
            self.assertEqual(schema.decode(), manifest['schema_id'])
            self.assertEqual(metadata.decode(), manifest['metadata_sha256'])
            for entry in manifest['files']:
                payload = archive.read(entry['size'])
                self.assertEqual(hashlib.sha256(payload).hexdigest(), entry['sha256'])
                self.assertEqual(payload, (REFERENCE / entry['path']).read_bytes())
    def test_wrong_rom_and_size_leave_existing_output(self):
        self.output.write_bytes(b'original')
        bad = self.directory / 'bad.NdS'
        bad.write_bytes(ROM.read_bytes())
        with bad.open('r+b') as target:
            target.seek(-1, os.SEEK_END)
            target.write(bytes([target.read(1)[0] ^ 1]))
        for candidate in (bad, self.directory / 'short.nds'):
            if candidate.name == 'short.nds':
                candidate.write_bytes(b'bad')
            with self.assertRaises(ValueError):
                convert(candidate, self.output)
            self.assertEqual(self.output.read_bytes(), b'original')
            self.assertEqual(list(self.directory.glob('*.part')), [])
    def test_cancellation_at_all_phases(self):
        for phase, _ in PHASES:
            with self.subTest(phase=phase):
                self.output.write_bytes(b'original')
                cancellation = threading.Event()
                def progress(current, done, total):
                    if current == phase:
                        cancellation.set()
                with self.assertRaises(Cancelled):
                    convert(ROM, self.output, progress, cancellation)
                self.assertEqual(self.output.read_bytes(), b'original')
                self.assertEqual(list(self.directory.glob('*.part')), [])
    def test_input_alias_and_failure(self):
        alias = self.directory / 'alias.sm64ds'
        alias.symlink_to(ROM)
        before = hashlib.sha256(ROM.read_bytes()).hexdigest()
        with self.assertRaises(ValueError):
            convert(ROM, alias)
        with self.assertRaises(FileNotFoundError):
            convert(ROM, self.directory / 'missing' / 'game.sm64ds')
        self.assertEqual(hashlib.sha256(ROM.read_bytes()).hexdigest(), before)
    def test_corrupt_recipe_payload_fails_before_commit(self):
        import core
        manifest = recipes()
        manifest['files'][0]['sha256'] = '0' * 64
        original = core.recipes
        core.recipes = lambda: manifest
        try:
            self.output.write_bytes(b'original')
            with self.assertRaises(ValueError):
                convert(ROM, self.output)
            self.assertEqual(self.output.read_bytes(), b'original')
            self.assertEqual(list(self.directory.glob('*.part')), [])
        finally:
            core.recipes = original


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('rom', type=Path)
    parser.add_argument('reference_repo', type=Path)
    args = parser.parse_args()
    ROM, REFERENCE = args.rom.resolve(), args.reference_repo.resolve()
    unittest.main(argv=['test_packer.py'], verbosity=2)
