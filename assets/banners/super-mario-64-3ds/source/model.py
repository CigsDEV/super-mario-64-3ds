import sys, math, json, struct, base64, io
from pathlib import Path
import numpy as np, cv2
from PIL import Image
from scipy.ndimage import distance_transform_edt
from shapely.geometry import Polygon
from shapely.geometry.polygon import orient
from shapely import constrained_delaunay_triangles
from shapely.ops import unary_union
P=Path(sys.argv[2]).resolve();P.mkdir(parents=True,exist_ok=True)
REF=Path(sys.argv[1]); im=np.array(Image.open(REF).convert('RGB')); H,W=im.shape[:2]
hh,ss,vv=cv2.split(cv2.cvtColor(im,cv2.COLOR_RGB2HSV))
def contour(mask,box,tol):
 x,y,w,h=box; region=mask[y:y+h,x:x+w].astype('uint8')
 region=cv2.morphologyEx(region,cv2.MORPH_CLOSE,np.ones((3,3),'uint8'))
 cc,hi=cv2.findContours(region,cv2.RETR_CCOMP,cv2.CHAIN_APPROX_SIMPLE)
 j=max(range(len(cc)),key=lambda i:cv2.contourArea(cc[i]))
 def pts(c):return (cv2.approxPolyDP(c,tol,True)[:,0]+[x+.5,y+.5]).tolist()
 return orient(Polygon(pts(cc[j]),[pts(c) for i,c in enumerate(cc) if hi[0,i,3]==j and cv2.contourArea(c)>70]).buffer(0),1)
def curve(s):
 import re
 tokens=iter(re.findall('[MLCZ]|-?[0-9.]+',s));ret=[];p=None
 for op in tokens:
  if op=='Z':break
  if op in ['M','L']:p=np.array([float(next(tokens)),float(next(tokens))]);ret.append(p.copy())
  elif op=='C':
   a,b,c=np.array([float(next(tokens)) for _ in range(6)]).reshape(3,2)
   for t in np.linspace(0,1,21)[1:]:ret.append((1-t)**3*p+3*t*(1-t)**2*a+3*t*t*(1-t)*b+t**3*c)
   p=c
 return np.array(ret)+[175,513]
supermask=(hh>81)&(hh<112)&(ss>57)&(vv>65)
green=(hh>35)&(hh<86)&(ss>92)&(vv>65)
red=((hh<8)|(hh>170))&(ss>148)&(vv>65)
defs=[('SUPER_S',supermask,(176,0,219,188)),('SUPER_U',supermask,(390,0,177,190)),('SUPER_P',supermask,(570,0,186,195)),('SUPER_E',supermask,(730,0,176,178)),('SUPER_R',supermask,(900,0,244,181)),('MARIO_M',(hh>91)&(hh<139)&(ss>88)&(vv>70),(15,204,436,325)),('MARIO_A',green,(415,224,280,294)),('MARIO_R',(hh>18)&(hh<37)&(ss>100)&(vv>150),(685,215,280,295)),('MARIO_I',red,(965,220,143,300)),('MARIO_O',green,(1072,278,310,243)),('64_6',red,(1204,147,126,133)),('64_4',red,(1331,147,114,132))]
geom={name:contour(mask,box,1.7 if name[:2]!='64' else 1.05) for name,mask,box in defs}
chrome={
 '3DS_3':('M 46 58 C 54 23 104 6 176 6 C 258 6 314 18 322 49 C 333 76 307 91 274 98 C 315 103 332 121 326 143 C 319 179 262 198 178 198 C 85 198 21 185 22 131 L 123 131 C 127 151 148 155 174 155 C 208 155 225 148 225 133 C 225 116 204 111 172 111 L 140 111 L 144 77 L 180 77 C 210 77 226 68 224 55 C 222 41 203 36 178 36 C 153 36 138 42 132 58 Z',None),
 '3DS_D':('M 338 15 L 477 15 C 574 15 627 34 637 78 C 657 159 603 192 518 194 L 329 194 Z','M 427 49 L 472 49 C 513 49 541 61 545 89 C 550 129 534 151 487 155 L 424 155 Z'),
 '3DS_S':('M 645 59 C 651 27 703 12 775 12 C 866 12 923 29 936 71 L 833 71 C 825 52 800 48 772 48 C 742 48 731 54 733 62 C 735 73 756 79 806 88 C 908 105 957 117 962 145 C 971 183 901 201 801 201 C 706 201 646 185 633 132 L 745 132 C 747 152 769 162 806 163 C 838 164 856 158 854 149 C 851 140 829 136 782 127 C 695 111 633 105 645 59 Z',None)}
for n,(ext,hole) in chrome.items():
 geom[n]=orient(Polygon(curve(ext),[curve(hole)] if hole else []).simplify(.75),1)
# Do not let neighbouring colour islands form false strokes in the golden R.
# Add the section of A's left leg occluded by the M in front. Its visible tip
# is the small green triangle below the central notch.
g=geom['MARIO_A']
geom['MARIO_A']=orient(g.union(Polygon([(436,318),(509,242),(467,421),(335,450),(305,441),(387,343)])).buffer(0),1)
# Angular strokes: replace rounded pixel samples at corners by their line intersections.
corners={
'SUPER_S':[(388,29),(351,47),(322,32),(286,54),(369,98),(332,145),(245,170),(199,140),(275,111),(211,59),(291,11),(362,11)],
'SUPER_U':[(420,15),(471,15),(455,125),(511,107),(515,43),(550,38),(553,125),(519,158),(428,173),(400,138)],
'SUPER_P':[(606,15),(681,15),(741,38),(748,90),(689,146),(640,146),(636,177),(591,177)],
'SUPER_E':[(759,32),(858,21),(848,49),(799,50),(795,78),(857,76),(849,99),(789,99),(811,136),(882,123),(902,151),(763,169),(739,116),(763,93)],
'SUPER_R':[(907,12),(1029,10),(1068,31),(1080,92),(1052,112),(1108,146),(1065,173),(988,117),(991,171),(934,173)],
'MARIO_M':[(40,517),(164,230),(242,229),(264,281),(317,229),(396,248),(443,457),(356,490),(361,420),(309,328),(230,415),(184,351),(140,518)],
'MARIO_A':[(305,440),(515,238),(598,252),(688,506),(589,507),(584,465),(460,427),(451,418),(337,451)],
'MARIO_R':[(708,224),(814,223),(918,263),(924,353),(855,387),(957,452),(887,499),(777,393),(774,479),(709,479),(700,459)],
'MARIO_I':[(981,234),(1042,234),(1099,505),(999,505)],
'MARIO_O':[(1085,336),(1160,295),(1258,295),(1370,354),(1363,470),(1194,507),(1109,439)]}
for n,pts in corners.items():
 geom[n]=orient(Polygon(pts,[r.coords for r in geom[n].interiors if Polygon(r).area>300]),1)
holes={'SUPER_P':[(646,63),(718,61),(685,109),(642,109)],
 'SUPER_R':[(967,27),(1039,57),(996,96),(974,83)],
 'MARIO_A':[(476,376),(536,297),(562,302),(582,397)],
 'MARIO_R':[(778,257),(860,314),(797,368),(776,346)],
 'MARIO_O':[(1169,381),(1217,345),(1293,388),(1272,425),(1204,433)],
 '64_4':[(1376,186),(1390,219),(1362,219)]}
for n,hole in holes.items():geom[n]=orient(Polygon(geom[n].exterior,[hole]),1)
for n in ('64_4','64_6'):
 geom[n]=orient(geom[n].simplify(2.25),1)
# Corresponding vertices on the colour/ink and ink/timber boundaries.
# Counters in the reference are not parallel offsets of the coloured faces.
counter_openings={
 'SUPER_P':[(661,73),(690,73),(675,98),(660,98)],
 'SUPER_R':[(985,48),(1016,61),(994,83),(990,79)],
 'MARIO_A':[(506,366),(543,316),(545,320),(555,377)],
 'MARIO_R':[(797,290),(831,317),(798,347),(795,345)],
 'MARIO_O':[(1194,385),(1220,365),(1268,391),(1258,411),(1214,417)]}
m_ink=[(3,539),(149,213),(255,212),(275,246),(306,211),(415,233),
       (469,470),(329,523),(335,423),(303,372),(224,458),(192,405),(159,539)]

def registered(pts, source, target):
 return np.asarray([target[source.index(tuple(pt))] for pt in pts],dtype=float)

def outline_widths(pts, width):
 # Sample interior sections of each straight edge. Against black background
 # the outer limit is unobservable, so retain the geometric outline there.
 direction=np.roll(pts,-1,axis=0)-pts
 direction/=np.linalg.norm(direction,axis=1)[:,None]
 normal=np.column_stack((direction[:,1],-direction[:,0]))
 measured=[]
 for pt, end, out in zip(pts,np.roll(pts,-1,axis=0),normal):
  samples=[]
  for t in (.20,.35,.5,.65,.8):
   line=pt*(1-t)+end*t+np.arange(38)[:,None]*out
   x,y=np.rint(line).astype(int).T
   values=vv[y.clip(0,H-1),x.clip(0,W-1)]
   dark=np.flatnonzero(values[:6]<46)
   if not len(dark):continue
   start=dark[0]+1
   clear=np.flatnonzero((values[start:-1]>52)&(values[start+1:]>52))
   if len(clear):samples.append(start+clear[0]-.5)
  measured.append(np.median(samples) if len(samples)>=3 and np.ptp(samples)<5 else width)
 padding=np.clip(measured,width*.6,width*1.7)
 offsets=[]
 for i,pt in enumerate(pts):
  pair=np.array([normal[i-1],normal[i]])
  if abs(np.linalg.det(pair))<.1:delta=normal[i]*padding[i]
  else:delta=np.linalg.solve(pair,padding[[i-1,i]])
  offsets.append(pt+delta)
 candidate=Polygon(offsets)
 return np.asarray(offsets) if candidate.is_valid else None
names=list(geom);meshes=[];wide=320;factor=wide/W
def style(n):
 if n.startswith('SUPER'):return 10.8,-.8,3.5,.875,(752,1378)
 if n.startswith('MARIO'):return 17,1.7+(.30 if n.endswith('_M') else 0),3.55,.901,(762,1087)
 if n.startswith('64'):return 3.1,2.05,1.18,.94,(1000,624)
 return 0,3.14,.85,.979,(560,1420)
def wc(p):
 x,y,z=p;f=1-z/44.786
 return [(x-W/2)*factor*44.786/(120/math.tan(math.pi/12))*f,1+(H/2-y)*factor*44.786/(120/math.tan(math.pi/12))*f,z]
def triang(loops):
 g=Polygon(loops[0],loops[1:]);assert g.is_valid,(name,g)
 lut={tuple(p):i for i,p in enumerate(np.vstack(loops))}
 return [[lut[tuple(p)] for p in t.exterior.coords[:3]] for t in constrained_delaunay_triangles(g).geoms]
for ni,name in enumerate(names):
 g=geom[name];width,z,dep,s,pivot=style(name);metal=name.startswith('3DS');num=name.startswith('64')
 loops=[np.array(r.coords[:-1]) for r in [g.exterior,*g.interiors]]
 front=[];outer=[]
 for j,pts in enumerate(loops):
  before=pts-np.roll(pts,1,axis=0);before/=np.linalg.norm(before,axis=1)[:,None];after=np.roll(before,-1,axis=0)
  on=np.stack([(before+after)[:,1],-(before+after)[:,0]],1)
  on/=np.maximum(np.linalg.norm(on,axis=1)[:,None],.0001)
  off=on/np.maximum(.49,np.sum(on*np.stack([before[:,1],-before[:,0]],1),axis=1)[:,None])
  ink=width if not j else min(width,6.7)
  front.append(pts)
  profile=pts+off*ink
  if j and name in counter_openings:
   profile=registered(pts,holes[name],counter_openings[name])
  elif not j and name=='MARIO_M':
   profile=registered(pts,corners[name],m_ink)
  elif not j and name in corners:
   measured=outline_widths(pts,width)
   if measured is not None:profile=measured
  outer.append(profile)
 # Perimeters share vertices between depth rings. The bevel and dark lip form
 # part of the solid, including the interior walls of each counter.
 def shape_at(t):return [a*(1-t)+b*t for a,b in zip(front,outer)]
 def transform(l,depth,scale=1):return np.vstack([q*scale+(1-scale)*np.array(pivot) for q in l])
 stages=[(outer,-dep,s),(outer,-dep*.93,s+.003),(outer,-.18,1.0),(shape_at(.94),-.06,1),(front,0,1)]
 if metal:
  centroid=np.array([g.centroid.x,g.centroid.y])
  inset=[q*.974+.026*centroid if j==0 else q*1.055-.055*q.mean(0) for j,q in enumerate(loops)]
  stages=[(front,-dep,s),(front,-dep*.82,s+.002),(front,-.17,1),(front,-.08,1),(inset,0,1)]
 levels=[transform(ls,d,sc) for ls,d,sc in stages]
 lens=[len(q) for q in loops];N=sum(lens)
 verts=np.vstack([np.c_[arr,np.full(N,z+d)] for arr,(_,d,_) in zip(levels,stages)])
 polys=[]; ty=[]; uvs=[]; wallinfo=[]
 border=np.vstack(outer);edge_lengths=[np.linalg.norm(np.roll(q,-1,axis=0)-q,axis=1) for q in outer]
 length=sum(np.sum(q) for q in edge_lengths);off=0;arc=0
 for j,edges in enumerate(edge_lengths):
  for i,el in enumerate(edges):
   a=off+i;b=off+(i+1)%len(edges);u0=arc/length;arc+=el;u1=arc/length
   wallinfo.append((a,b,u0,u1))
   for k in range(4):
    f=[k*N+a,k*N+b,(k+1)*N+b,(k+1)*N+a]
    # Orient local polygons outward in final Y-up coordinates.
    f=f[::-1];polys.append(f)
    if k in (0,1) or metal and k==2:
     v0=[1,.90,.14,.04,0][k];v1=[1,.90,.14,.04,0][k+1]
     ty.append('WALL');uvs.append([(u0,v1),(u1,v1),(u1,v0),(u0,v0)])
    elif metal:ty.append('PAINT');uvs.append(None)
    else:ty.append('INK');uvs.append(None)
  off+=len(edges)
 def slices(arr):
  return np.split(arr,np.cumsum(lens)[:-1])
 for j,side in [(0,'BACK'),(4,'PAINT')]:
  for f in triang(slices(levels[j])):
   inds=[j*N+i for i in f]
   # GEOS can emit either orientation; ensure positive z on front face.
   aa,bb,cc=verts[inds,:2]
   if ((bb[0]-aa[0])*(cc[1]-aa[1])-(bb[1]-aa[1])*(cc[0]-aa[0])>0)==(j==4):inds.reverse()
   polys.append(inds);ty.append(side);uvs.append(None)
 meshes.append(dict(name=name,verts=verts,faces=polys,ty=ty,uvs=uvs,wall=wallinfo,levels=levels,z=z,metal=metal,num=num))
# Visibility pass in the supplied camera prevents neighbouring letters being painted onto sidewalls.
Z=np.full((H,W),-1e5,'f'); owner=np.full((H,W),-1,'i')
def raster(v,faces,who,zbuf,ID):
 for face in faces:
  for k in range(1,len(face)-1):
   t=v[[face[0],face[k],face[k+1]]];lo=np.maximum(0,np.floor(t[:,:2].min(0)).astype(int));hi=np.minimum([W,H],np.ceil(t[:,:2].max(0)).astype(int)+1)
   if np.any(hi<=lo):continue
   A,B=t[1:,:2]-t[0,:2];det=A[0]*B[1]-A[1]*B[0]
   if abs(det)<1.e-7:continue
   yy,xx=np.mgrid[lo[1]:hi[1],lo[0]:hi[0]];x=xx+.5-t[0,0];y=yy+.5-t[0,1]
   a=(x*B[1]-y*B[0])/det;b=(A[0]*y-A[1]*x)/det;zz=t[0,2]+a*(t[1,2]-t[0,2])+b*(t[2,2]-t[0,2])
   good=(a>=0)&(b>=0)&(a+b<=1)&(zz>zbuf[yy,xx]);zbuf[yy[good],xx[good]]=zz[good];ID[yy[good],xx[good]]=who
for k,m in enumerate(meshes):raster(m['verts'],m['faces'],k,Z,owner)
# Each face is its own continuous patch. The source contributes only colours of that letter.
facepaint=im.copy()
for k,m in enumerate(meshes):
 name=m['name'];g=geom[name];mask=np.zeros((H,W),'uint8');cv2.fillPoly(mask,[np.int32(g.exterior.coords)],255)
 for hole in g.interiors:cv2.fillPoly(mask,[np.int32(hole.coords)],0)
 good=mask>0
 if not m['metal']:good&=next(t[1] for t in defs if t[0]==name)
 else:good&=(ss<55)&(vv>55)
 # Isolated highlights are part of the metal, not source noise.
 valid=np.nonzero(good)
 if not len(valid[0]):raise ValueError(name)
 x0,y0,x1,y1=g.buffer(14).bounds;x0=max(0,int(x0));y0=max(0,int(y0));x1=min(W,int(x1)+2);y1=min(H,int(y1)+2)
 reg=np.s_[y0:y1,x0:x1];dist,near=distance_transform_edt(~good[reg],return_indices=True)
 tex=im[reg][tuple(near)].copy()
 if name=='MARIO_A':
  ax,ay,aw,ah=1168,592,268,135
  boundsA=(x0,y0,x1-x0,y1-y0)
  facepaint[ay:ay+ah,ax:ax+aw]=cv2.resize(tex,(aw,ah),interpolation=cv2.INTER_AREA)
 else:
  paint=mask[reg]>0
  facepaint[reg][paint]=tex[paint]
# Unwrap each wall by arc length. Gaps and the reverse sides receive a continuous authored
# gold/chrome finish; visible stretches pick up the facets on the photographic reference.
wall=np.zeros((128,256,3),'uint8')
for k,m in enumerate(meshes):
 n=m['name']; perimeter=geom[n].length; strip=np.zeros((8,256,3),'float32');known=np.zeros((8,256),bool);L=m['levels'];rng=np.random.default_rng(211+k)
 for a,b,u0,u1 in m['wall']:
  for col in range(max(0,math.ceil(u0*256-.5)),min(256,math.ceil(u1*256-.5))):
   t=((col+.5)/256-u0)/(u1-u0);top=L[2][a]*(1-t)+L[2][b]*t;back=L[0][a]*(1-t)+L[0][b]*t
   delta=L[2][b]-L[2][a];normal=np.array([delta[1],-delta[0]])/max(.001,np.linalg.norm(delta));light=np.clip(.64+.31*normal@[-.7,-.72],.27,1.1)
   for row in range(8):
    depth=row/7;pt=top*(1-depth)+back*depth;x,y=np.int32(pt+.5);x=int(np.clip(x,0,W-1));y=int(np.clip(y,0,H-1))
    tooth=(1-((col*.147+depth*.44+k*.19)%1))*.30
    if m['metal'] or m['num']:
     tone=np.interp(depth,[0,.2,.42,.68,.85,1],[.93,.48,.26,.57,.83,.42]);fill=np.array([192,198,202])*(tone+.27*light)
    else:
     # Keep the cut blocks at a common physical pitch on concealed sides too.
     along=(col+.5)/256*perimeter
     thick=depth*style(n)[2]*30
     course=math.floor((thick+.09*along)/18)
     phase=(along*.053+thick*.021+.44*course)%1
     cut=.24*(1-phase)+.065*math.cos(2.1*course+int(along*.053)*1.45)
     fill=np.array([238,151,74])*(light+cut)
    strip[row,col]=fill
    color=im[y,x].astype(float);r,g,bv=color
    valid=(ss[y,x]<64 and vv[y,x]>30) if m['metal'] else (r>50 and r>g*1.11 and g>bv*1.13) or (m['num'] and ss[y,x]<60 and vv[y,x]>60)
    if valid and owner[y,x]==k and abs(Z[y,x]-(m['z']+(-.18*(1-depth)-style(n)[2]*depth)))<.6:
     known[row,col]=True;strip[row,col]=color
 # Extend sampled side shading only a short distance into covered portions.
 if known.any():
  dist,near=distance_transform_edt(~known,return_indices=True)
  weight=np.clip(1-dist/4,0,1)[:,:,None];strip=strip*(1-weight)+strip[tuple(near)]*weight
 wall[k*8:k*8+8]=np.uint8(np.clip(strip,0,255))
wall[120:]=[8,7,8]
wall[120:,40:75]=[103,63,36];wall[120:,90:130]=[89,95,100]
Image.fromarray(facepaint).resize((512,256),Image.Resampling.LANCZOS).save(P/'faces.png')
Image.fromarray(wall).save(P/'walls.png')
# Extract only the golden timber. The frontal UV chart is separate from the
# painted letters so an occluded wall never acquires an enamel letter when turned.
wood_valid=(im[:,:,0].astype(float)>im[:,:,1]*1.085)&(im[:,:,1].astype(float)>im[:,:,2]*1.10)&(im[:,:,0]>46)
for n,g in geom.items():
 cut=np.zeros((H,W),'uint8');poly=g.buffer(3.5)
 cv2.fillPoly(cut,[np.int32(poly.exterior.coords)],1)
 for hole in poly.interiors:cv2.fillPoly(cut,[np.int32(hole.coords)],0)
 wood_valid&=(cut==0)
wood_valid[146:312,1200:]=False
distance,nearest=distance_transform_edt(~wood_valid,return_indices=True)
extended=im[tuple(nearest)].astype(float)
# Continue the pattern in hidden areas with short, bevelled sections and staggered joints.
Y,X=np.mgrid[:H,:W];row=np.floor((Y+.28*X)/18)
pitch=(X-.32*Y+row*6.7)/16.5;phase=pitch%1
tone=.75+.34*(1-phase)+.12*np.cos(np.floor(pitch)*1.7+row*2.1)
tone+=.09*np.exp(-((phase-.08)/.09)**2)-.13*np.exp(-((phase-.97)/.045)**2)
fallback=np.clip(tone[:,:,None]*np.array([223,154,90]),0,255)
weight=np.clip(1-(distance-2)/7,0,1)[:,:,None]
wood=np.uint8(np.clip(extended*weight+fallback*(1-weight),0,255))
Image.fromarray(wood).resize((512,256),Image.Resampling.LANCZOS).save(P/'wood.png')
for k,m in enumerate(meshes):
 if m['metal'] or m['num']:continue
 for j,(f,t) in enumerate(zip(m['faces'],m['ty'])):
  if t!='WALL':continue
  poly=m['verts'][f,:2]
  e1,e2=poly[1]-poly[0],poly[2]-poly[0]
  # A front-visible wall projects with clockwise winding in top-down image coordinates.
  if e1[0]*e2[1]-e1[1]*e2[0] < -.5:m['ty'][j]='WOOD'
  if m['name']=='MARIO_M':
   endpoints=m['levels'][2][np.unique(np.asarray(f)%len(m['levels'][2]))]
   if len(endpoints)==2 and {tuple(q) for q in endpoints}=={m_ink[5],m_ink[6]}:
    m['ty'][j]='INK'
buf=bytearray();views=[];access=[]
def chunk(raw,target=None):
 while len(buf)%4:buf.append(0)
 entry=dict(buffer=0,byteOffset=len(buf),byteLength=len(raw));buf.extend(raw)
 if target:entry['target']=target
 views.append(entry);return len(views)-1
def attr(raw,ty,ct=5126):
 v=np.array(raw,dtype='<f4' if ct==5126 else '<u2')
 d=dict(bufferView=chunk(v.tobytes(),34962 if ct==5126 else 34963),componentType=ct,count=len(v),type=ty)
 if ty=='VEC3':d.update(min=v.min(0).tolist(),max=v.max(0).tolist())
 access.append(d);return len(access)-1
nodes=[];gmeshes=[];number=0
for k,m in enumerate(meshes):
 pts=np.array([wc(p) for p in m['verts']]);home=pts.mean(0);prims=[]
 for material in [0,1,2]:
  pos=[];norm=[];tex=[];ix=[];dedup={}
  for f,typ,uv in zip(m['faces'],m['ty'],m['uvs']):
   if material!=(2 if typ=='WOOD' else 0 if typ=='PAINT' else 1):continue
   n=np.cross(pts[f[1]]-pts[f[0]],pts[f[2]]-pts[f[0]]);n/=max(1e-12,np.linalg.norm(n))
   zi=[]
   for ii,idx in enumerate(f):
    if typ in ('PAINT','WOOD'):
     x,y,_=m['verts'][idx]
     if typ=='PAINT' and m['name']=='MARIO_A':
      bx,by,bw,bh=boundsA;x=ax+(x-bx)*aw/bw;y=ay+(y-by)*ah/bh
     uvw=[x/W,y/H]
    elif typ=='INK':uvw=[6/256,124/128]
    elif typ=='BACK':uvw=[(106 if m['metal'] else 53)/256,124/128]
    else:
     u,d=uv[ii];uvw=[(.5+u*255)/256,(k*8+.5+d*7)/128]
    # Store only the attributes each surface needs and share identical corners.
    value=tuple(np.round([*(pts[idx]-home),*n,*uvw],6))
    if value not in dedup:
     dedup[value]=len(pos);pos.append(value[:3]);norm.append(value[3:6]);tex.append(value[6:])
    zi.append(dedup[value])
   for j in range(1,len(zi)-1):ix.extend([zi[0],zi[j],zi[j+1]])
  if pos:
   prims.append(dict(attributes=dict(POSITION=attr(pos,'VEC3'),NORMAL=attr(norm,'VEC3'),TEXCOORD_0=attr(tex,'VEC2')),indices=attr(ix,'SCALAR',5123),material=material));number+=len(ix)//3
 nodes.append(dict(name=m['name'],translation=home.tolist(),mesh=len(gmeshes)));gmeshes.append(dict(name=m['name'],primitives=prims))
imageids=[chunk((P/f).read_bytes()) for f in ['faces.png','walls.png','wood.png']]
g=dict(asset=dict(version='2.0'),nodes=nodes,meshes=gmeshes,scene=0,scenes=[dict(nodes=list(range(len(nodes))))],buffers=[dict(byteLength=len(buf))],bufferViews=views,accessors=access,images=[dict(name=n,mimeType='image/png',bufferView=i) for i,n in zip(imageids,['Faces','EdgeFinish','Wood'])],textures=[dict(source=i,sampler=0) for i in range(3)],samplers=[dict(magFilter=9729,minFilter=9729,wrapS=33071,wrapT=33071)],extensionsUsed=['KHR_materials_unlit'],materials=[dict(name=n,pbrMetallicRoughness=dict(baseColorTexture=dict(index=i),metallicFactor=0,roughnessFactor=.33),extensions={'KHR_materials_unlit':{}}) for i,n in enumerate(['Enamel','Edge','Timber'])])
js=json.dumps(g,separators=(',',':')).encode();js+=b' '*((-len(js))%4);buf+=b'\0'*((-len(buf))%4)
(P/'Super Mario 64 3DS.glb').write_bytes(struct.pack('<4sII',b'glTF',2,28+len(js)+len(buf))+struct.pack('<I4s',len(js),b'JSON')+js+struct.pack('<I4s',len(buf),b'BIN\0')+buf)
print(number,'triangles',len(nodes),'letters')
