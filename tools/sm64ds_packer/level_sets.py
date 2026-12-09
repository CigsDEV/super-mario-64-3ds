"""Static per-level file sets of SM64DS (European ASMP rev0), from the ROM.

Every file a level can open during play, derived from the game's own code and
tables (no console recording):
  * code: the file ids passed to the loaders (LoadFile*, Model::LoadAndSetFile,
    SharedFilePtr::Construct and its variants) in the ARM9 and the overlays,
    followed through literal pools, immediates and id tables (u16/u32 arrays
    indexed by an actor's variant). Ids below 0x80A name ROM files (the handle
    table of ov000); archive ids (data_0208ecf4: first/end id per archive)
    name members of the .narc archives;
  * modules: ARM9, ov001 and ov002 are resident in every level; a level adds
    its level overlay (data_020758c8), its object overlays (data_02075998
    indices into data_02075804) and ov098+ov102 (ov060 for 0x24/0x26/0x28);
  * the level record (data_02092208): stage model, collision, minimap
    ICG/ICL, every other file of the stage directory (minimap screens) and
    the skybox (data_02075620);
  * fader wipes (0x020755e0/f0, 0x02075600), the shared models of
    data_020756f0 and the archives;
  * sound (data/sound_data.sdat): every sequence and sequence archive with
    its banks and wave archives (music changes, jingles and effects load them
    during play, the boot group included: consoles reload it), plus the
    level's group (0x02075768; level 6 also groups 4 and 5).

derive(rom_bytes, ndsrom) -> dict:
  'common':  {'play': paths, 'archived': members, 'load': paths, 'sound': ids}
  'levels':  {id: the same keys (only what the common sets lack) + 'modules'}
'play'/'load' paths are below the ROM file system root (the package's
extracted/dsd/files/): 'play' files can be opened during play, 'load' files
only by the level load (stage geometry/collision, archives the load unpacks).
'archived' are archive members ('ar0/data/player/mario_model.bmd', below the
package's extracted/dsd/archives/): the game reads them from the archive in
RAM, the renderer reads their native banks. 'sound' are SDAT file ids.
"""
from __future__ import annotations
import struct

LEVELS = 52
HANDLE_TABLE, HANDLE_COUNT = 0x020BD4B8, 0x80A
# BL target -> argument register holding the file handle.
LOADERS = {0x0201816c: 0, 0x020182ac: 0, 0x02018100: 0, 0x02016f9c: 1, 0x0201799c: 1, 0x02017934: 1,
           0x020178cc: 1, 0x02017a24: 1, 0x02017ae4: 1, 0x02017acc: 1, 0x02017b4c: 1, 0x02017e48: 1,
           0x02017e0c: 1}
LEVEL_OVERLAY = 0x020758c8      # s32[52]
OBJECT_GROUPS = 0x02075804      # u32[7][7] overlay ids (index 0: none)
LEVEL_OBJECTS = 0x02075998      # u8[52][7] 1-based group indices
LEVEL_RECORDS = 0x02092208      # u32[52] -> record in the level overlay
SKYBOXES = 0x02075620           # u16[] handles, skybox id - 1
WIPES = (0x020755e0, 0x020755f0, 0x02075600)  # u16[7] handles each
SHARED_MODELS = 0x020756f0      # u16[12]
LEVEL_SOUND = 0x02075768        # u8[52][3] group, bank, music
SKYBOX_COUNT = 11
ARCHIVE_TABLE, ARCHIVE_COUNT = 0x0208ecf4, 13  # {u32, u32, u16 first id, u16 end id, name*, path*}
# Archives the load unpacks (Stage::InitResources: LoadArchive(0) arc0,
# LoadTextNarcs c2d + the language's message archive, archiveIdx: en1 and
# the VS archives); ar1 (LoadArchive(7), on demand) can be read during play.
ARCHIVES_LOAD = ('ARCHIVE/arc0.narc', 'ARCHIVE/c2d.narc', 'ARCHIVE/cee.narc', 'ARCHIVE/cef.narc',
                 'ARCHIVE/ceg.narc', 'ARCHIVE/cei.narc', 'ARCHIVE/ces.narc', 'ARCHIVE/en1.narc',
                 'ARCHIVE/vs1.narc', 'ARCHIVE/vs2.narc', 'ARCHIVE/vs3.narc', 'ARCHIVE/vs4.narc')
ARCHIVES_PLAY = ('ARCHIVE/ar1.narc',)
# GetSoundGroupID: level 6 switches to groups 4 and 5 by act.
LEVEL_SOUND_GROUPS = {6: (4, 5)}
TABLE_LIMIT = 64


def _rot(imm):
    shift, value = (imm >> 8 & 15) * 2, imm & 255
    return ((value >> shift) | (value << (32 - shift))) & 0xffffffff


class Code:
    """The game's ARM9 (decompressed) and overlays, addressable by RAM address."""

    def __init__(self, rom, ndsrom):
        arm9 = rom.arm9
        footer = arm9.find(b'\x21\x06\xc0\xde')
        if footer < 8:
            raise ValueError('ARM9 without a code footer')
        end = struct.unpack_from('<I', arm9, footer - 8)[0] - rom.arm9RamAddress
        self.arm9 = ndsrom.decompress_code(arm9[:end]) + arm9[end:]
        self.modules = {'arm9': (rom.arm9RamAddress, self.arm9)}
        for number, overlay in rom.loadArm9Overlays().items():
            self.modules[number] = (overlay.ramAddress, overlay.data)

    def u16(self, module, address):
        base, data = self.modules[module]
        return struct.unpack_from('<H', data, address - base)[0]

    def u32(self, module, address):
        base, data = self.modules[module]
        return struct.unpack_from('<I', data, address - base)[0]

    def owner(self, address, prefer):
        """Module containing a RAM address (overlays share addresses: prefer the caller's)."""
        for name in (prefer, 'arm9'):
            base, data = self.modules[name]
            if base <= address < base + len(data):
                return name
        return None


def _value(data, at, reg, depth=0):
    """Backward constant tracking of `reg` before the instruction at `at`.
    Returns ('const', v), ('table', base, offset, width) or None."""
    for k in range(1, 20):
        j = at - 4 * k
        if j < 0:
            return None
        w = struct.unpack_from('<I', data, j)[0]
        if w >> 28 != 0xE:
            continue
        if (w >> 25) & 7 == 5:  # branch; a call clobbers r0-r3
            if reg < 4 and (w >> 24) & 1:
                return None
            if not (w >> 24) & 1:
                return None
            continue
        halfword = (w >> 25) & 7 == 0 and (w >> 4) & 9 == 9 and (w >> 5) & 3
        if (w >> 26) & 3 == 0 and not halfword and not ((w >> 25) & 1 == 0 and (w >> 4) & 9 == 9):
            op, rd, rn, immediate = (w >> 21) & 15, (w >> 12) & 15, (w >> 16) & 15, (w >> 25) & 1
            if rd != reg or op in (8, 9, 10, 11):
                continue
            if immediate:
                imm = _rot(w & 0xfff)
                if op == 13:
                    return ('const', imm)
                if op == 15:
                    return ('const', ~imm & 0xffffffff)
                if depth >= 5:
                    return None
                src = _value(data, j, rn, depth + 1)
                if not src or src[0] != 'const':
                    return None
                result = {4: src[1] + imm, 2: src[1] - imm, 12: src[1] | imm, 0: src[1] & imm}.get(op)
                return None if result is None else ('const', result & 0xffffffff)
            rm = w & 15
            if op == 13 and w & 0xff0 == 0 and depth < 5:
                return _value(data, j, rm, depth + 1)
            if op == 4 and depth < 5:  # add rd, rn, rm(<<s): a table base plus an index
                for base_reg in (rn, rm):
                    src = _value(data, j, base_reg, depth + 1)
                    if src and src[0] == 'const':
                        return ('const', src[1])
            return None
        if halfword:
            load, rd = (w >> 20) & 1, (w >> 12) & 15
            if rd != reg or not load:
                continue
            if (w >> 5) & 3 != 1 or depth >= 5:  # ldrh only
                return None
            offset = ((w >> 4) & 0xf0 | w & 15) if (w >> 22) & 1 else 0
            if not (w >> 23) & 1:
                offset = -offset
            base = _value(data, j, (w >> 16) & 15, depth + 1)
            return ('table', base[1], offset, 2) if base and base[0] == 'const' else None
        if (w >> 26) & 3 == 1:
            load, rd, rn = (w >> 20) & 1, (w >> 12) & 15, (w >> 16) & 15
            if rd != reg or not load:
                continue
            if rn == 15 and not (w >> 25) & 1:
                off = w & 0xfff
                addr = j + 8 + (off if (w >> 23) & 1 else -off)
                if 0 <= addr <= len(data) - 4:
                    value = struct.unpack_from('<I', data, addr)[0]
                    return ('const', value & 0xff if (w >> 22) & 1 else value)
                return None
            if (w >> 22) & 1 or depth >= 5:
                return None
            offset = 0 if (w >> 25) & 1 else (w & 0xfff)
            if not (w >> 23) & 1:
                offset = -offset
            base = _value(data, j, rn, depth + 1)
            return ('table', base[1], offset, 4) if base and base[0] == 'const' else None
        if (w >> 25) & 7 == 4 and (w >> 20) & 1 and (w >> reg) & 1:
            return None
    return None


def code_handles(code, valid):
    """{module: set(file id)} passed to the file loaders; valid(id) -> bool."""
    found = {name: set() for name in code.modules}
    for name, (base, data) in code.modules.items():
        for j in range(0, len(data) - 3, 4):
            w = struct.unpack_from('<I', data, j)[0]
            if w >> 24 != 0xEB:
                continue
            offset = w & 0xffffff
            if offset & 0x800000:
                offset -= 1 << 24
            target = base + j + 8 + offset * 4
            if target not in LOADERS:
                continue
            value = _value(data, j, LOADERS[target])
            if not value:
                continue
            if value[0] == 'const':
                if valid(value[1]):
                    found[name].add(value[1])
                continue
            _, table, offset, width = value
            owner = code.owner(table + offset, name)
            if owner is None:
                continue
            tbase, tdata = code.modules[owner]
            at = table + offset - tbase
            for _ in range(TABLE_LIMIT):
                if at + width > len(tdata):
                    break
                entry = struct.unpack_from('<H' if width == 2 else '<I', tdata, at)[0]
                if not valid(entry):
                    break
                found[name].add(entry)
                at += width
    return found


class Sound:
    def __init__(self, sdat):
        if sdat[:4] != b'SDAT':
            raise ValueError('Invalid sound archive')
        self.sdat = sdat
        self.info, self.fat = struct.unpack_from('<I4xI', sdat, 0x18)
        count = struct.unpack_from('<I', sdat, self.fat + 8)[0]
        self.sizes = [struct.unpack_from('<II', sdat, self.fat + 12 + 16 * i)[1] for i in range(count)]
        records = struct.unpack_from('<8I', sdat, self.info + 8)
        self.records = [self._entries(records[k]) for k in range(8)]

    def _entries(self, offset):
        at = self.info + offset
        n = struct.unpack_from('<I', self.sdat, at)[0]
        return list(struct.unpack_from(f'<{n}I', self.sdat, at + 4))

    def _record(self, kind, index):
        table = self.records[kind]
        return self.info + table[index] if 0 <= index < len(table) and table[index] else None

    def file(self, kind, index):
        at = self._record(kind, index)
        return None if at is None else struct.unpack_from('<H', self.sdat, at)[0]

    def bank(self, index):
        at = self._record(2, index)
        if at is None:
            return set()
        wars = struct.unpack_from('<4H', self.sdat, at + 4)
        return {struct.unpack_from('<H', self.sdat, at)[0]} | {self.file(3, w) for w in wars if w != 0xffff} - {None}

    def sequence(self, index):
        at = self._record(0, index)
        if at is None:
            return set()
        return {struct.unpack_from('<H', self.sdat, at)[0]} | self.bank(struct.unpack_from('<H', self.sdat, at + 4)[0])

    def group(self, index):
        at = self._record(5, index)
        out = set()
        if at is None:
            return out
        for k in range(struct.unpack_from('<I', self.sdat, at)[0]):
            kind, _, _, item = struct.unpack_from('<BBHI', self.sdat, at + 4 + 8 * k)
            if kind == 0:
                out |= self.sequence(item)
            elif kind == 1:
                out |= self.bank(item)
            elif kind in (2, 3):
                out |= {self.file(1 if kind == 3 else 3, item)} - {None}
        return out

    def sequence_archive(self, index):
        """The archive file and every bank (+ wave archives) its sequences use."""
        file_id = self.file(1, index)
        if file_id is None:
            return set()
        offset = struct.unpack_from('<I', self.sdat, self.fat + 12 + 16 * file_id)[0]
        data = self.sdat[offset:offset + self.sizes[file_id]]
        out = {file_id}
        if data[:4] != b'SSAR' or data[16:20] != b'DATA':
            raise ValueError('Invalid sequence archive')
        count = struct.unpack_from('<I', data, 28)[0]
        for k in range(count):
            out |= self.bank(struct.unpack_from('<H', data, 32 + 12 * k + 4)[0])
        return out

    def every_sequence(self):
        """Closure of every sequence and sequence archive (music and effects)."""
        out = set()
        for i in range(len(self.records[0])):
            out |= self.sequence(i)
        for i in range(len(self.records[1])):
            out |= self.sequence_archive(i)
        return {f for f in out if self.sizes[f]}


def derive(rom_bytes, ndsrom):
    rom = ndsrom.NintendoDSRom(rom_bytes)
    code = Code(rom, ndsrom)
    names = rom.filenames
    files = {}
    for i in range(len(rom.files)):
        path = names.filenameOf(i)
        if path:
            files[path] = len(rom.files[i])
    base0, ov0 = code.modules[0]
    ids = {}  # file id -> ('play', path) | ('archived', member, archive path)
    for h in range(HANDLE_COUNT):
        p = struct.unpack_from('<I', ov0, HANDLE_TABLE - base0 + 4 * h)[0] - base0
        path = ov0[p:ov0.index(0, p)].decode('ascii')
        if files.get(path):
            ids[h] = ('play', path)
    def text(address):
        owner = code.owner(address, 'arm9')
        base, data = code.modules[owner]
        return data[address - base:data.index(0, address - base)].decode('ascii')
    for k in range(ARCHIVE_COUNT):
        first, end, name, path = struct.unpack_from('<HHII', code.arm9, ARCHIVE_TABLE - code.modules['arm9'][0] + 20 * k + 8)
        path = text(path).lstrip('/')
        narc = ndsrom.NARC(rom.files[names.idOf(path)])
        for j in range(end - first):
            inner = narc.filenames.filenameOf(j)
            if inner and len(narc.files[j]):
                ids[first + j] = ('archived', text(name) + '/' + inner, path)
    def resolve(file_ids, out):
        for i in file_ids:
            entry = ids.get(i)
            if entry and entry[0] == 'play':
                out['play'].add(entry[1])
            elif entry:
                out['archived'].add(entry[1])
                out['load'].add(entry[2])
    found = code_handles(code, ids.__contains__)
    arm9_base = code.modules['arm9'][0]
    groups = [[code.u32('arm9', OBJECT_GROUPS + 28 * i + 4 * j) for j in range(7)] for i in range(7)]
    def modules(level):
        overlay = struct.unpack_from('<i', code.arm9, LEVEL_OVERLAY - arm9_base + 4 * level)[0]
        out = [overlay] if overlay >= 0 else []
        for i in range(7):
            index = code.arm9[LEVEL_OBJECTS - arm9_base + 7 * level + i]
            if index and groups[i][index]:
                out.append(groups[i][index])
        return out + ([60] if level in (0x24, 0x26, 0x28) else [98, 102])
    # Skyboxes are per level (the level record); the ARM9 table of all of them
    # is not a common dependency.
    skyboxes = [code.u16('arm9', SKYBOXES + 2 * i) for i in range(SKYBOX_COUNT)]
    common_ids = set()
    for name in ('arm9', 1, 2):
        common_ids |= found[name]
    common_ids -= set(skyboxes)
    for table in WIPES:
        common_ids |= {code.u16('arm9', table + 2 * i) for i in range(7)}
    common_ids |= {code.u16('arm9', SHARED_MODELS + 2 * i) for i in range(12)}
    sound = Sound(rom.files[names.idOf('data/sound_data.sdat')])
    common = {'play': {p for p in ARCHIVES_PLAY if files.get(p)}, 'archived': set(), 'load': set(ARCHIVES_LOAD),
              'sound': sound.every_sequence() | {f for f in sound.group(0) if sound.sizes[f]}}
    resolve(common_ids, common)
    common['load'] -= common['play']
    levels = {}
    for level in range(LEVELS):
        mods = modules(level)
        level_ids = set()
        for m in mods:
            level_ids |= found.get(m, set())
        out = {'play': set(), 'archived': set(), 'load': set(), 'sound': set(), 'modules': mods}
        record = code.u32('arm9', LEVEL_RECORDS + 4 * level)
        if mods and code.owner(record, mods[0]) == mods[0]:
            model, collision, icg, icl = (code.u16(mods[0], record + k) for k in (8, 10, 12, 14))
            level_ids |= {icg, icl}
            skybox = (code.u32(mods[0], record + 0x18) >> 4) & 0x1f
            if 0 < skybox <= SKYBOX_COUNT:
                level_ids.add(skyboxes[skybox - 1])
            geometry = {'play': set(), 'archived': set(), 'load': set()}
            resolve({model, collision}, geometry)
            out['load'] |= geometry['play'] | geometry['load']
            out['archived'] |= geometry['archived']
            stage = ids.get(model, ('', ''))[1]
            if stage.startswith('data/stage/'):  # minimap screens of every area
                directory = stage.rsplit('/', 1)[0] + '/'
                out['play'] |= {p for p, n in files.items() if p.startswith(directory) and n} - out['load']
        resolve(level_ids, out)
        group, _, music = code.arm9[LEVEL_SOUND - arm9_base + 3 * level:][:3]
        sounds = sound.group(group) | (sound.sequence(music) if music != 255 else set())
        for extra in LEVEL_SOUND_GROUPS.get(level, ()):
            sounds |= sound.group(extra)
        out['sound'] = {f for f in sounds if sound.sizes[f]}
        for key in ('play', 'archived', 'load', 'sound'):
            out[key] -= common[key]
        out['load'] -= out['play']
        levels[level] = out
    return {'common': common, 'levels': levels, 'sound_sizes': sound.sizes, 'file_sizes': files}
