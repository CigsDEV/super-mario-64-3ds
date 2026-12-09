"""Build the logo-only HOME banner.

usage: build_banner.py SCALE OUT_DIR PYCGFX_DIR [SOUND.wav]

One Logo bone with a Y-axial billboard (as the BUILD148 logo banner that works
on the consoles), the logo scaled about its centre, RGBA4 textures no wider
than 256 px and a CGFX well under the HOME Menu's 0x80000 bytes.

The materials are pycgfx's own, untouched: the same texture combiners,
lighting and sampler as the Minish Cap, Link to the Past and Dusklight banners
that work on the consoles. The logo-80 and logo-88 banners froze the HOME
Menu (Old and New) when selected; they were the only ones whose combiner
stages 1 and 2 had been rewritten to an "unlit" copy of stage 0, while their
textures, sound and container matched working banners. Only data values
change here: roughness 1 (pycgfx's weakest specular) so the logo is not
washed out.
SOUND.wav: at most 3 s (make_star_sound.py renders the star fanfare from the
owner's ROM; neither the sound nor the .bnr belongs in the repository).
"""
from pathlib import Path
import io, json, struct, subprocess, sys, wave, importlib.util
import numpy as np
from PIL import Image
import gltflib

HERE = Path(__file__).resolve().parent.parent
scale = float(sys.argv[1])
sound = Path(sys.argv[4]).resolve() if len(sys.argv) > 4 else None
out = Path(sys.argv[2]).resolve(); out.mkdir(parents=True, exist_ok=True)
lib = Path(sys.argv[3]).resolve(); sys.path.insert(0, str(lib))
spec = importlib.util.spec_from_file_location('convert_banner', lib / 'main.py')
conv = importlib.util.module_from_spec(spec); spec.loader.exec_module(conv)
from cgfx import swizzler
from cgfx.txob import TextureFormat
from cgfx.sobj import BillboardMode

raw = (HERE / 'Super Mario 64 3DS.glb').read_bytes()
n = struct.unpack_from('<I', raw, 12)[0]
doc = json.loads(raw[20:20 + n]); data = raw[28 + n:]

def view(i):
    v = doc['bufferViews'][i]; o = v.get('byteOffset', 0); return data[o:o + v['byteLength']]

def acc(i):
    a = doc['accessors'][i]; v = doc['bufferViews'][a['bufferView']]
    return np.frombuffer(data, offset=v.get('byteOffset', 0),
                         dtype='<f4' if a['componentType'] == 5126 else '<u2',
                         count=a['count'] * {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3}[a['type']]).reshape(a['count'], -1)

groups = [[] for _ in range(3)]
for node in doc['nodes']:
    for pr in doc['meshes'][node['mesh']]['primitives']:
        a = pr['attributes']
        groups[pr['material']].append((acc(a['POSITION']) + node['translation'], acc(a['NORMAL']),
                                       acc(a['TEXCOORD_0']), acc(pr['indices'])))
points = np.vstack([g[0] for group in groups for g in group])
centre = (points.min(0) + points.max(0)) / 2

buf = bytearray(); views = []; attrs = []
def put(arr, kind):
    while len(buf) % 4: buf.append(0)
    b = arr.tobytes(); views.append(dict(buffer=0, byteOffset=len(buf), byteLength=len(b))); buf.extend(b)
    a = dict(bufferView=len(views) - 1, componentType=5123 if kind == 'SCALAR' else 5126, count=len(arr), type=kind)
    if kind == 'VEC3': a.update(min=arr.min(axis=0).tolist(), max=arr.max(axis=0).tolist())
    attrs.append(a); return len(attrs) - 1

# Keep the source's 40 primitives (largest 936 vertices) instead of merging them per material:
# the merged Edge shape (4,737 vertices, ~152 KB vertex buffer) froze the HOME Menu. The largest
# shape in a banner proven on the consoles is 3,625 vertices / ~87 KB (BUILD148 logo-v2).
MAX_SHAPE_VERTICES = 1024
prims = []
for k, group in enumerate(groups):
    for pos, normal, st, idx in group:
        assert len(pos) <= MAX_SHAPE_VERTICES, len(pos)
        pos = pos if scale == 1 else (pos - centre) * scale + centre
        prims.append(dict(material=k, attributes={'POSITION': put(pos.astype('<f4'), 'VEC3'),
                                                  'NORMAL': put(np.ascontiguousarray(normal), 'VEC3'),
                                                  'TEXCOORD_0': put(np.ascontiguousarray(st), 'VEC2')},
                          indices=put(idx.astype('<u2'), 'SCALAR')))
for image, name in zip(doc['images'], ('faces', 'walls', 'wood')):
    (out / (name + '.png')).write_bytes(view(image['bufferView']))
# pycgfx ignores KHR_materials_unlit; drop it and use roughness 1 (weakest specular).
materials = [dict(name=m['name'], pbrMetallicRoughness=dict(baseColorTexture=m['pbrMetallicRoughness']['baseColorTexture'],
                                                             metallicFactor=0, roughnessFactor=1))
             for m in doc['materials']]
g = dict(asset=doc['asset'], scene=0, scenes=[{'nodes': [0]}], nodes=[dict(name='Logo', mesh=0)],
         meshes=[dict(name='Logo', primitives=prims)], materials=materials,
         textures=[dict(source=t['source']) for t in doc['textures']],  # pycgfx's default sampler (repeat), as the working banners
         images=[dict(name=nm, uri=f + '.png') for nm, f in [('Faces', 'faces'), ('EdgeFinish', 'walls'), ('Wood', 'wood')]],
         buffers=[dict(byteLength=len(buf), uri='bake.bin')], bufferViews=views, accessors=attrs)
(out / 'bake.bin').write_bytes(buf); (out / 'bake.gltf').write_text(json.dumps(g))

BAYER = (np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]) + .5) / 16

def rgba4(im):
    """Ordered dither to 4 bits per channel (values n*17), so the RGBA4
    packing is exact and the logo's gradients do not band."""
    a = np.asarray(im).astype(np.float64)
    h, w = a.shape[:2]
    t = np.tile(BAYER, (h // 4 + 1, w // 4 + 1))[:h, :w, None]
    q = np.clip(np.floor(a / 17 + t), 0, 15) * 17
    q[..., 3] = np.round(a[..., 3] / 17) * 17
    return Image.fromarray(q.astype(np.uint8), 'RGBA')

def tex(cgfx, gltf, i, normal=False):
    source = gltf.model.images[i]; name = source.name
    if name not in cgfx.data.textures:
        size = {'Faces': (256, 128), 'Wood': (256, 64), 'EdgeFinish': (128, 64)}[name]
        im = Image.open(out / source.uri).convert('RGBA').resize(size, Image.Resampling.LANCZOS)
        t = swizzler.to_txob(rgba4(im).transpose(Image.Transpose.FLIP_TOP_BOTTOM), TextureFormat.RGBA4)
        t.name = name; cgfx.data.textures.add(name, t)
    return cgfx.data.textures[name]
conv.gltf_get_texture = tex
native = conv.convert_gltf(gltflib.GLTF.load(str(out / 'bake.gltf'), load_file_resources=True))
model = native.data.models['COMMON']
model.skeleton.bones.dict.regenerate()
for m in model.meshes.data.contents:
    sh = model.shapes.data.contents[m.shape_index]
    b = model.skeleton.bones[sh.primitive_sets.data.contents[0].related_bones.data.contents[0]]
    b.billboard_mode = BillboardMode.YAxial; m.mesh_node_name = b.name  # as the BUILD148 logo-v2 banner (meshes keep pycgfx's names)
# The HOME Menu froze on banners with rewritten combiners: keep pycgfx's textured, lit stages.
for key in model.materials:
    stages = model.materials[key].fragment_shader.texture_combiners
    assert [(c.src_rgb, c.combine_rgb) for c in stages[:3]] == [(0x030, 1), (0x0F1, 1), (0xFE2, 8)], key
cg = conv.write(native)
# Working banners on the owner's consoles: 71-430 KB. Keep the same margin.
assert len(cg) <= 440 * 1024, len(cg)
def texture_offsets(blob):
    """Offsets of every ImageTexture's pixel data (TXOB type 0x20000011)."""
    found, at = [], 0
    while (at := blob.find(b'TXOB', at + 1)) > 0:
        if struct.unpack_from('<I', blob, at - 4)[0] != 0x20000011: continue
        image = at + 52 + struct.unpack_from('<i', blob, at + 52)[0]
        found.append(image + 12 + struct.unpack_from('<i', blob, image + 12)[0])
    return found
# pycgfx issue #2: the HOME Menu freezes when texture data is not 128-byte aligned in the CGFX
# (all three banners that froze on the consoles had it at offset % 128 == 112).
offsets = texture_offsets(cg)
assert len(offsets) == 3 and all(o % 128 == 0 for o in offsets), [hex(o) for o in offsets]
(out / 'Super Mario 64 3DS.cgfx').write_bytes(cg)
if sound is None:
    # Same as the BUILD148 banner that worked: 0.25 s of 32 kHz silence.
    sound = out / 'silence.wav'
    with wave.open(str(sound), 'wb') as w:
        w.setparams((1, 2, 32000, 0, 'NONE', 'not compressed')); w.writeframes(bytes(16000))
with wave.open(str(sound)) as w:
    seconds = w.getnframes() / w.getframerate()
    assert w.getsampwidth() == 2 and seconds <= 3.0, (w.getsampwidth(), seconds)
subprocess.run([str(Path.home() / 'devkitpro/tools/bin/bannertool'), 'makebanner', '-ci', str(out / 'Super Mario 64 3DS.cgfx'),
                '-a', str(sound), '-o', str(out / 'Super Mario 64 3DS.bnr')], check=True)
for f in ('bake.bin', 'bake.gltf', 'faces.png', 'walls.png', 'wood.png', 'silence.wav'):
    (out / f).unlink(missing_ok=True)
print('scale', scale, 'centre', centre.round(4).tolist(), 'extent', (np.ptp(points, 0) * scale).round(3).tolist(), 'CGFX', len(cg))
