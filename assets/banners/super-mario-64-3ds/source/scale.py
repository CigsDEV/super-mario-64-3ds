"""Rebuild the logo-only HOME banner at another size.

usage: scale.py SCALE OUT_DIR PYCGFX_DIR

Same steps as package.py (one Logo bone, Y-axial billboard, unlit combiners,
native RGB565 textures, silent audio), but the logo vertices are scaled about
the logo's bounding-box centre, so it stays centred in the HOME banner camera
and only its size changes. Textures come from the images embedded in
'Super Mario 64 3DS.glb'.
"""
from pathlib import Path
import io, json, struct, subprocess, sys, wave, importlib.util
import numpy as np
from PIL import Image
import gltflib

HERE = Path(__file__).resolve().parent.parent
scale = float(sys.argv[1])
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

prims = []
for k, group in enumerate(groups):
    ps = []; ns = []; uv = []; ix = []; base = 0
    for pos, normal, st, idx in group:
        ps.append(pos if scale == 1 else (pos - centre) * scale + centre)
        ns.append(normal); uv.append(st); ix.append(idx + base); base += len(pos)
    prims.append(dict(material=k, attributes={'POSITION': put(np.vstack(ps).astype('<f4'), 'VEC3'),
                                              'NORMAL': put(np.vstack(ns), 'VEC3'),
                                              'TEXCOORD_0': put(np.vstack(uv), 'VEC2')},
                      indices=put(np.vstack(ix).astype('<u2'), 'SCALAR')))
for image, name in zip(doc['images'], ('faces', 'walls', 'wood')):
    (out / (name + '.png')).write_bytes(view(image['bufferView']))
g = dict(asset=doc['asset'], scene=0, scenes=[{'nodes': [0]}], nodes=[dict(name='Logo', mesh=0)],
         meshes=[dict(name='Logo', primitives=prims)], materials=doc['materials'], textures=doc['textures'],
         samplers=doc['samplers'],
         images=[dict(name=nm, uri=f + '.png') for nm, f in [('Faces', 'faces'), ('EdgeFinish', 'walls'), ('Wood', 'wood')]],
         buffers=[dict(byteLength=len(buf), uri='bake.bin')], bufferViews=views, accessors=attrs)
(out / 'bake.bin').write_bytes(buf); (out / 'bake.gltf').write_text(json.dumps(g))

def tex(cgfx, gltf, i, normal=False):
    source = gltf.model.images[i]; name = source.name
    if name not in cgfx.data.textures:
        size = {'Faces': (512, 128), 'Wood': (512, 128), 'EdgeFinish': (128, 64)}[name]
        im = Image.open(out / source.uri).resize(size, Image.Resampling.LANCZOS).transpose(Image.Transpose.FLIP_TOP_BOTTOM)
        t = swizzler.to_txob(im, TextureFormat.RGB565); t.name = name; cgfx.data.textures.add(name, t)
    return cgfx.data.textures[name]
conv.gltf_get_texture = tex
native = conv.convert_gltf(gltflib.GLTF.load(str(out / 'bake.gltf'), load_file_resources=True))
model = native.data.models['COMMON']
model.skeleton.bones.dict.regenerate()
for m in model.meshes.data.contents:
    sh = model.shapes.data.contents[m.shape_index]
    b = model.skeleton.bones[sh.primitive_sets.data.contents[0].related_bones.data.contents[0]]
    b.billboard_mode = BillboardMode.YAxial; m.mesh_node_name = b.name; m.name = sh.name = 'Logo_' + str(m.shape_index)
for key in model.materials:
    mat = model.materials[key]
    for stage in (1, 2):
        co = mat.fragment_shader.texture_combiners[stage]; co.src_rgb = 15; co.combine_rgb = 0
cg = conv.write(native); assert len(cg) <= 524288
(out / 'Super Mario 64 3DS.cgfx').write_bytes(cg)
with wave.open(str(out / 'silence.wav'), 'wb') as w:
    w.setparams((1, 2, 16000, 0, 'NONE', 'not compressed')); w.writeframes(bytes(1600))
subprocess.run([str(Path.home() / 'devkitpro/tools/bin/bannertool'), 'makebanner', '-ci', str(out / 'Super Mario 64 3DS.cgfx'),
                '-a', str(out / 'silence.wav'), '-o', str(out / 'Super Mario 64 3DS.bnr')], check=True)
for f in ('bake.bin', 'bake.gltf', 'faces.png', 'walls.png', 'wood.png', 'silence.wav'):
    (out / f).unlink()
print('scale', scale, 'centre', centre.round(4).tolist(), 'extent', (np.ptp(points, 0) * scale).round(3).tolist(), 'CGFX', len(cg))
