"""Render an SDAT sequence (default NCS_BGM_STAR, the star fanfare) as the HOME banner sound.

usage: make_star_sound.py ROM.nds PORT_SOURCE_DIR OUT.wav [SEQUENCE]
       (NCS_BGM_START: the jingle when Mario jumps into a painting / star select)

The sequence is played by the port's own sequence player
(port/audio/sseq_decoder.cpp + third_party/sseqplayer), compiled here for the
Mac by render_sequence.cpp. The banner sounds that work on the owner's
consoles are PCM16 of at most 2.99 s, so the 4-second fanfare is cut at 2.99 s
with a cosine fade from 2.45 s, then normalised to -1 dBFS. The output comes
from the owner's ROM: keep it (and the .bnr) out of the repository.
"""
from pathlib import Path
import struct, subprocess, sys, tempfile, wave
import numpy as np

ROM, PORT, OUT = (Path(a).resolve() for a in sys.argv[1:4])
SEQUENCE = sys.argv[4] if len(sys.argv) > 4 else 'NCS_BGM_STAR'
RATE, SECONDS, FADE = 32728, 2.99, 2.45
HERE = Path(__file__).resolve().parent


def nitro_file(rom, wanted):
    """Bytes of one file from the NDS file system."""
    fnt, _, fat, _ = struct.unpack_from('<IIII', rom, 0x40)

    def walk(directory, path):
        sub, first, _ = struct.unpack_from('<IHH', rom, fnt + (directory & 0xfff) * 8)
        p, fid = fnt + sub, first
        while rom[p]:
            kind = rom[p]; p += 1
            name = rom[p:p + (kind & 0x7f)].decode('latin1'); p += kind & 0x7f
            if kind & 0x80:
                child = struct.unpack_from('<H', rom, p)[0]; p += 2
                found = walk(child, path + name + '/')
                if found: return found
            else:
                if path + name == wanted:
                    start, end = struct.unpack_from('<II', rom, fat + fid * 8)
                    return rom[start:end]
                fid += 1
        return None
    data = walk(0xF000, '')
    if data is None: raise SystemExit(f'{wanted} not in ROM')
    return data


def sequence_index(sdat, wanted):
    symb = struct.unpack_from('<I', sdat, 0x10)[0]
    seq = symb + struct.unpack_from('<I', sdat, symb + 8)[0]
    count = struct.unpack_from('<I', sdat, seq)[0]
    for i, off in enumerate(struct.unpack_from(f'<{count}I', sdat, seq + 4)):
        if off and sdat[symb + off:sdat.index(b'\0', symb + off)] == wanted: return i
    raise SystemExit(f'{wanted!r} not in SDAT')


sdat = nitro_file(ROM.read_bytes(), 'data/sound_data.sdat')
index = sequence_index(sdat, SEQUENCE.encode())
with tempfile.TemporaryDirectory() as temp:
    temp = Path(temp)
    (temp / 'sound.sdat').write_bytes(sdat)
    tool = temp / 'render'
    subprocess.run(['clang++', '-std=c++17', '-O2', f'-I{PORT}', f'-I{PORT}/third_party/sseqplayer',
                    str(HERE / 'render_sequence.cpp'), str(PORT / 'audio/sseq_decoder.cpp'),
                    *map(str, sorted((PORT / 'third_party/sseqplayer').glob('*.cpp'))), '-o', str(tool)], check=True)
    subprocess.run([str(tool), str(temp / 'sound.sdat'), str(index), str(RATE), str(temp / 'full.wav'), '8'], check=True)
    with wave.open(str(temp / 'full.wav')) as w:
        pcm = np.frombuffer(w.readframes(w.getnframes()), '<i2').reshape(-1, 2).astype(np.float64)
full_seconds = len(pcm) / RATE
frames = int(RATE * SECONDS)
pcm = pcm[:frames]
t = np.arange(len(pcm)) / RATE
gain = np.where(t < FADE, 1.0, 0.5 + 0.5 * np.cos(np.pi * np.clip((t - FADE) / (SECONDS - FADE), 0, 1)))
pcm *= gain[:, None]
pcm *= (32767 * 10 ** (-1 / 20)) / np.abs(pcm).max()
OUT.parent.mkdir(parents=True, exist_ok=True)
with wave.open(str(OUT), 'wb') as w:
    w.setparams((2, 2, RATE, 0, 'NONE', 'not compressed'))
    w.writeframes(np.round(pcm).astype('<i2').tobytes())
print(f'{SEQUENCE} (sequence {index}) full {full_seconds:.2f} s')
print(f'{SEQUENCE} (sequence {index}) -> {OUT} {len(pcm) / RATE:.2f} s {RATE} Hz stereo')
