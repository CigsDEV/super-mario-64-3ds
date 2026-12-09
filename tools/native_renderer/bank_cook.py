"""Cook the native renderer banks (.nmd/.nim) from a verified ASMP rev0 ROM.

Shared by the .sm64ds converter (tools/sm64ds_packer/core.py) and
tools/native_renderer/prepare_sd.py. The result is checked against the bank
set compiled into the game (source/integrated_native/native_bank_set.hpp).

Two homes, one file:
- developer cook (tools.native_renderer in the repository): the reviewed
  profiles' source evidence is hash-checked against the pinned decomp checkout
  and module outputs must stay below the ignored build/;
- release cook (sm64ds.native in the converter backend assembled by
  tools/sm64ds_packer/bundle.py): no decomp checkout, no evidence checks, any
  work directory. ROM/NARC reading and decompression use the stdlib-only
  ndsrom.py in both homes. Stdlib-only Python 3.13+.
Both end in the same BANK_SET_SHA256 + BANK_COUNT check, which is what accepts
the output.

Each module runs in its own interpreter (sys.executable, isolated mode in a
release cook, any cwd) with an explicit sys.path, so it works from an embedded
Python with `-I` and never re-imports the host's __main__.
"""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

PACKAGE = __package__ or 'tools.native_renderer'
RELEASE = PACKAGE != 'tools.native_renderer'
if RELEASE:
    from ..core import bank_set_sha256
else:
    from tools.sm64ds_packer.core import bank_set_sha256

HERE = Path(__file__).resolve().parent
# Directory that must be on sys.path to import PACKAGE (repo root, or the backend folder).
IMPORT_ROOT = HERE.parents[PACKAGE.count('.')]
ROOT = Path(__file__).resolve().parents[2]
BANK_SOURCE = ROOT / 'third_party/sm64ds-3ds/sm64ds-decomp'
# Identity of the 542-bank set (BUILD 142 .. BUILD 161 RomFS native/).
BANK_SET_SHA256 = 'aafffb633f8b214cda380aef994e1f98515f2bfdadb3c2edc5c69f656c7f6015'
BANK_COUNT = 542
MODULES = ('author_catalog', 'particles', 'menu2d', 'backgrounds', 'font', 'menu_obj', 'menu_backdrops')
# Banks each module writes; cook progress counts banks (author_catalog is ~95 % of the time).
EXPECTED = {'author_catalog': 506, 'particles': 2, 'menu2d': 1, 'backgrounds': 1, 'font': 1,
            'menu_obj': 20, 'menu_backdrops': 11}
assert tuple(EXPECTED) == MODULES and sum(EXPECTED.values()) == BANK_COUNT
WORKER = ('import importlib, sys\n'
          'root, name = sys.argv[1:3]\n'
          'sys.path.insert(0, root)\n'
          'sys.exit(importlib.import_module(name).main(sys.argv[3:]))\n')


class CookCancelled(Exception):
    """Cancellation requested while the cook subprocesses ran."""


def verify_bank_source():
    if not (BANK_SOURCE / '.git').exists():
        raise ValueError('Run python3 tools/setup_dependencies.py --backend-only before cooking native banks')
    from tools.setup_dependencies import checkout
    lock = json.loads((ROOT / 'reference-native.lock.json').read_text())
    checkout(lock['decomp_repository'], lock['decomp_commit'], BANK_SOURCE, check_only=True)


def unpack_model_inputs(package, payload_offset, files, directory):
    """The model cooker needs the archive index and named BMDs from the verified companion payload."""
    with Path(package).open('rb') as stream:
        stream.seek(payload_offset)
        for entry in files:
            path = Path(entry['path'])
            if path.is_absolute() or '..' in path.parts:
                raise ValueError('Invalid companion recipe path')
            size = entry['size']
            if path == Path('build/assets/archives.tsv') or (
                    path.is_relative_to('extracted/dsd/archives') and path.suffix.lower() == '.bmd'):
                dest = directory / path
                dest.parent.mkdir(parents=True, exist_ok=True)
                data = stream.read(size)
                if hashlib.sha256(data).hexdigest() != entry['sha256']:
                    raise ValueError(f'Companion member failed verification: {path}')
                dest.write_bytes(data)
            else:
                stream.seek(size, os.SEEK_CUR)


def command(module, rom, output, options, release):
    """Interpreter command that runs PACKAGE.module.main(argv) from any cwd."""
    flags = ['-I', '-B', '-X', 'utf8'] if release else []
    argv = ['--rom', rom, '--output', output, *options, *(['--release-cook'] if release else [])]
    return [sys.executable, *flags, '-c', WORKER, str(IMPORT_ROOT),
            f'{PACKAGE}.{module}', *map(str, argv)]


def cook(rom, package, payload_offset, files, work, progress=None, cancel=None, release=None):
    """Cook every module into work/<module>/ and return {basename: bytes} of the bank set.

    The seven modules run in parallel processes; each writes only its own
    folder, so the output does not depend on scheduling. progress(done, total)
    counts banks (total BANK_COUNT). Raises CookCancelled when cancel is set;
    the processes are killed and reaped before returning.
    release: None = RELEASE (bundled copy); True skips the source-evidence
    checks and the build/ restriction.
    """
    progress = progress or (lambda done, total: None)
    release = RELEASE if release is None else release
    work, rom = Path(work).resolve(), Path(rom).resolve()
    if not release:
        verify_bank_source()
    unpack_model_inputs(package, payload_offset, files, work)
    options = {'author_catalog': ['--archives', work / 'build/assets/archives.tsv',
                                  '--archive-root', work / 'extracted/dsd'],
               'backgrounds': ['--variants']}
    env = {**os.environ, 'SM64DS_COOK_APPROXIMATE': '1', 'PYTHONDONTWRITEBYTECODE': '1'}
    hidden = getattr(subprocess, 'CREATE_NO_WINDOW', 0)  # no console windows from a Windows GUI host
    running, finished = {}, set()
    try:
        for module in MODULES:
            log = (work / f'{module}.log').open('wb')
            try:
                process = subprocess.Popen(command(module, rom, work / module, options.get(module, []), release),
                                           cwd=work if release else ROOT, env=env, stdin=subprocess.DEVNULL,
                                           stdout=log, stderr=subprocess.STDOUT, creationflags=hidden)
            except BaseException:
                log.close()
                raise
            running[module] = (process, log)
        reported, polled, partial = -1, 0.0, 0
        while True:
            if cancel is not None and cancel.is_set():
                raise CookCancelled('Conversion cancelled')
            for module, (process, log) in list(running.items()):
                code = process.poll()
                if code is None:
                    continue
                log.close()
                del running[module]
                if code:
                    tail = (work / f'{module}.log').read_text(errors='replace')[-600:]
                    raise ValueError(f'Native bank cook failed in {module} (exit {code}): {tail}')
                finished.add(module)
            done = sum(EXPECTED[m] for m in finished)
            if 'author_catalog' in running:
                if time.monotonic() - polled > 0.2:
                    # The model catalog writes its banks in place, one by one.
                    polled = time.monotonic()
                    try:
                        with os.scandir(work / 'author_catalog') as entries:
                            partial = min(EXPECTED['author_catalog'] - 1,
                                          sum(1 for entry in entries if entry.name.endswith('.nmd')))
                    except FileNotFoundError:
                        partial = 0
                done += partial
            if done != reported:
                reported = done
                progress(done, BANK_COUNT)
            if not running:
                break
            time.sleep(0.05)
    finally:
        for process, log in running.values():
            process.kill()
            process.wait()
            log.close()
    banks = {}
    for module in MODULES:
        for path in sorted((work / module).iterdir()):
            if path.suffix in ('.nmd', '.nim'):
                if path.name in banks:
                    raise ValueError(f'Duplicate bank: {path.name}')
                banks[path.name] = path.read_bytes()
    if len(banks) != BANK_COUNT or bank_set_sha256(banks) != BANK_SET_SHA256:
        raise ValueError('Generated native banks differ from the set this game build expects')
    return banks
