#!/usr/bin/env python3
"""Assemble the self-contained `sm64ds` converter backend package.

    python3 tools/sm64ds_packer/bundle.py [--output build/converter-backend]
                                          [--python /path/to/embedded/python3 ...]

Writes OUTPUT/sm64ds/ (replacing an earlier one), ready to be copied as
backend/sm64ds/ of the Forge 3DS Converter (all platforms share it):

  __init__.py, __main__.py   package + CLI (python -IB <backend>/sm64ds --rom R --output O)
  core.py, recipes.json.zlib converter (tools/sm64ds_packer)
  level_sets.py              static per-level preload sets, from the ROM
  preload_seed.json          console recordings that cross-check them
  native/                    bank cook + its module import closure and profiles
                             (tools/native_renderer, including the stdlib-only
                             ndsrom.py ROM/NARC reader), run as a release cook
  CREDITS.txt, MANIFEST.json file list with sha256 (MANIFEST.json excludes itself)

Only repository source files are copied (no third-party code); no ROM, bank,
dump or other build output. The cook needs no Pillow (it is only used by
the developer --preview options) and no platform-specific files. --python runs
an import smoke test of the result under each given interpreter (-IB, any cwd).
"""
import argparse
import ast
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PACKER = ROOT / 'tools/sm64ds_packer'
NATIVE = ROOT / 'tools/native_renderer'
# Optional imports that must stay inside functions (developer --preview output only).
LAZY_ONLY = {'PIL'}
# Third-party code that must never reach the bundle (GPL ndspy was replaced by ndsrom.py).
FORBIDDEN_TEXT = (b'ndspy',)
FORBIDDEN_SUFFIXES = {'.nds', '.nmd', '.nim', '.sm64ds', '.bin', '.rgba', '.u16', '.png', '.sav', '.cia', '.3dsx'}

PACKAGE_INIT = '''"""SM64DS data.sm64ds converter backend (assembled by tools/sm64ds_packer/bundle.py).

    from sm64ds import core
    core.convert(rom, output, progress, cancel)   # see core.py

Stdlib-only Python 3.13+. The native bank cook runs as a release cook
(sm64ds/native); ROM/NARC reading is the bundled stdlib-only native/ndsrom.py.
"""
'''
PACKAGE_MAIN = '''"""python -IB <backend>/sm64ds --rom ROM.nds --output data.sm64ds"""
import sys
from pathlib import Path

if not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sm64ds.core import main  # noqa: E402

sys.exit(main())
'''
NATIVE_INIT = '"""Release copy of tools/native_renderer: the native bank cook and its modules."""\n'


def module_closure():
    """bank_cook + its cook modules and every sibling module they import, by AST."""
    cooker = ast.parse((NATIVE / 'bank_cook.py').read_text())
    roots = next(ast.literal_eval(node.value) for node in cooker.body if isinstance(node, ast.Assign)
                 and any(getattr(t, 'id', None) == 'MODULES' for t in node.targets))
    pending, found = ['bank_cook', *roots], {}
    while pending:
        name = pending.pop()
        if name in found:
            continue
        path = NATIVE / f'{name}.py'
        tree = ast.parse(path.read_text(), str(path))
        found[name] = tree
        lazy = {id(sub) for func in ast.walk(tree) if isinstance(func, (ast.FunctionDef, ast.AsyncFunctionDef))
                for sub in ast.walk(func)}
        for node in ast.walk(tree):
            if isinstance(node, ast.ImportFrom) and node.level == 1 and node.module:
                pending.append(node.module)
                continue
            names = ([alias.name for alias in node.names] if isinstance(node, ast.Import) else
                     [node.module] if isinstance(node, ast.ImportFrom) and node.level == 0 else [])
            for full in names:
                first = full.split('.')[0]
                if (NATIVE / f'{first}.py').is_file():
                    pending.append(first)  # flat-import fallback of a sibling
                elif first in ('tools', '__future__') or first in sys.stdlib_module_names:
                    continue
                elif first in LAZY_ONLY and id(node) in lazy:
                    continue
                else:
                    raise SystemExit(f'{path.name}: unsupported import {full} for a stdlib-only backend')
    return found


def profiles(trees):
    """JSON profiles the bundled modules read by default (Path(__file__).with_name(...))."""
    names = set()
    for name in trees:
        names.update(re.findall(r"with_name\('([A-Za-z0-9_]+\.json)'\)", (NATIVE / f'{name}.py').read_text()))
    return sorted(names)


def copy_checked(source, destination):
    data = source.read_bytes()
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(data)


def git_revision():
    try:
        head = subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=ROOT, capture_output=True, text=True, check=True).stdout.strip()
        dirty = subprocess.run(['git', 'status', '--porcelain', '--', 'tools/sm64ds_packer', 'tools/native_renderer'],
                               cwd=ROOT, capture_output=True, text=True, check=True).stdout.strip()
        return head + ('+local-changes' if dirty else '')
    except (OSError, subprocess.CalledProcessError):
        return 'unknown'


def assemble(output):
    trees = module_closure()
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output, prefix='.bundle-') as temporary:
        package = Path(temporary) / 'sm64ds'
        for name in ('core.py', 'level_sets.py', 'recipes.json.zlib', 'preload_seed.json', 'CREDITS.txt'):
            copy_checked(PACKER / name, package / name)
        (package / '__init__.py').write_text(PACKAGE_INIT)
        (package / '__main__.py').write_text(PACKAGE_MAIN)
        (package / 'native/__init__.py').parent.mkdir()
        (package / 'native/__init__.py').write_text(NATIVE_INIT)
        for name in sorted(trees):
            copy_checked(NATIVE / f'{name}.py', package / 'native' / f'{name}.py')
        for name in profiles(trees):
            copy_checked(NATIVE / name, package / 'native' / name)
        files = {}
        for path in sorted(package.rglob('*')):
            if path.is_file():
                relative = path.relative_to(package).as_posix()
                if path.suffix.lower() in FORBIDDEN_SUFFIXES or '__pycache__' in path.parts or path.stat().st_size > 1 << 20:
                    raise SystemExit(f'Refusing to bundle {relative}')
                if any(text in path.read_bytes().lower() for text in FORBIDDEN_TEXT):
                    raise SystemExit(f'{relative} still references third-party code that must not be bundled')
                files[relative] = dict(bytes=path.stat().st_size, sha256=hashlib.sha256(path.read_bytes()).hexdigest())
        sys.path.insert(0, str(NATIVE.parent.parent))
        from tools.native_renderer import bank_cook
        from tools.sm64ds_packer import core
        manifest = dict(package='sm64ds', format=core.MAGIC.decode(), format_version=core.VERSION,
                        bank_set_sha256=bank_cook.BANK_SET_SHA256, bank_count=bank_cook.BANK_COUNT,
                        python='>=3.13 (stdlib only)', source_revision=git_revision(),
                        vendored={},
                        phases=[dict(name=name, share=share) for name, share in core.PHASES],
                        total_bytes=sum(f['bytes'] for f in files.values()), files=files)
        (package / 'MANIFEST.json').write_text(json.dumps(manifest, indent=2) + '\n')
        final = output / 'sm64ds'
        if final.exists():
            shutil.rmtree(final)
        package.rename(final)
    return final, manifest


def smoke(python, package):
    """Import every bundled module with python -IB from an unrelated cwd."""
    names = ['sm64ds.core', 'sm64ds.level_sets', 'sm64ds.native.bank_cook'] + [
        'sm64ds.native.' + p.stem for p in sorted((package / 'native').glob('*.py')) if p.stem != '__init__']
    code = ('import sys; sys.path.insert(0, sys.argv[1])\n'
            'import importlib\nfor name in sys.argv[2:]: importlib.import_module(name)\n'
            'from sm64ds.native import ndsrom; assert "ndspy" not in sys.modules\n'
            'from sm64ds import core; assert core.bank_cook().RELEASE\n'
            'assert core.rom_reader().__name__ == "sm64ds.native.ndsrom"\n'
            'assert core.level_sets_module().__name__ == "sm64ds.level_sets"\n'
            'print(sys.version.split()[0], "ok")\n')
    with tempfile.TemporaryDirectory() as cwd:
        result = subprocess.run([python, '-IB', '-c', code, str(package.parent), *names],
                                cwd=cwd, capture_output=True, text=True)
    if result.returncode:
        raise SystemExit(f'Import smoke test failed under {python}:\n{result.stderr}')
    return result.stdout.strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--output', type=Path, default=ROOT / 'build/converter-backend')
    parser.add_argument('--python', action='append', default=[], help='interpreter for an import smoke test (repeatable)')
    args = parser.parse_args()
    package, manifest = assemble(args.output)
    for python in args.python:
        print(f'{python}: {smoke(python, package)}')
    print(f'{package}: {len(manifest["files"])} files, {manifest["total_bytes"]} bytes '
          f'(+ MANIFEST.json), bank set {manifest["bank_set_sha256"][:12]}..')


if __name__ == '__main__':
    main()
