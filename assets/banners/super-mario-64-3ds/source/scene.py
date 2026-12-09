from pathlib import Path
import bpy,math,bmesh,sys
from mathutils import Vector as V
p=Path(sys.argv[sys.argv.index('--')+1]).resolve()
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=str(p/'Super Mario 64 3DS.glb'))
s=bpy.context.scene;s.render.engine='CYCLES';s.cycles.samples=4;s.render.film_transparent=True;s.view_settings.view_transform='Standard'
def camera(name,loc):
 cam=bpy.data.cameras.new(name);o=bpy.data.objects.new(name,cam);s.collection.objects.link(o);o.location=loc
 o.rotation_euler=(V((0,0,1))-o.location).to_track_quat('-Z','Y').to_euler();cam.lens=cam.sensor_width/(2*math.tan(math.pi/12)*5/3);return o
front=camera('HOME · frontal',(0,-44.786,1));side=camera('Volumen · tres cuartos',(17,-40,7))
s.camera=front;s.render.resolution_x=1200;s.render.resolution_y=720;s.render.resolution_percentage=100
for ob in bpy.context.scene.objects:
 if ob.type=='MESH':
  bm=bmesh.new();bm.from_mesh(ob.data);bmesh.ops.remove_doubles(bm,verts=list(bm.verts),dist=.000006)
  bmesh.ops.recalc_face_normals(bm,faces=list(bm.faces))
  assert all(e.is_manifold for e in bm.edges) and bm.calc_volume(signed=True)>0,ob.name
  print('CHECK',ob.name,'closed',len(bm.verts),'volume',bm.calc_volume(signed=True))
  bm.to_mesh(ob.data);bm.free();ob.data.update()
for a in bpy.context.screen.areas:
 if a.type=='VIEW_3D':
  a.spaces.active.region_3d.view_perspective='CAMERA';a.spaces.active.overlay.show_overlays=False;a.spaces.active.shading.color_type='TEXTURE';a.spaces.active.shading.light='FLAT'
s.render.filepath='//Frontal.png';bpy.context.preferences.filepaths.save_version=0
bpy.ops.file.pack_all();bpy.ops.wm.save_as_mainfile(filepath=str(p/'Super Mario 64 3DS.blend'),compress=True)
for c,n,w in [(front,'Frontal',1200),(side,'Tres cuartos',1200),(front,'HOME',400)]:
 s.camera=c;s.render.resolution_x=w;s.render.resolution_y=w*3//5;s.render.filepath=str(p/(n+'.png'));bpy.ops.render.render(write_still=True)
