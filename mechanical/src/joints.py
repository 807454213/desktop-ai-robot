"""Close the load path. The stock nylon horns must be drilled to the adapter, never print splines."""
from pathlib import Path
import cadquery as cq, numpy as np, json, trimesh
F=Path(__file__).resolve().parents[1]; W=F/'.work';D=F/'承力件';D.mkdir(exist_ok=True)
exec((F/'src/form.py').read_text(encoding='utf-8-sig').split('def box')[1].split('def add(')[0].join(['def box','']))
a=cq.Assembly.importStep(str(F/'step/F2-总装含操作件.step'))
data=json.loads((W/'controls.json').read_text())
s={k:o.obj for k,o in a.objects.items()if k!=a.name}
def old(k):
 v=s[k];return v.val()if hasattr(v,'val')else v
def drop(n):
 if n in a.objects:a.remove(n);data['parts'].pop(n)
def replace(n,v,g='pan',mat='shadow',printable=True):
 drop(n);v=v.clean(); assert v.isValid()and len(v.Solids())==1,(n,len(v.Solids()))
 s[n]=v
 V,T=v.tessellate(.035,.10)
 m=trimesh.Trimesh(vertices=[p.toTuple()for p in V],faces=T)
 m.update_faces(m.nondegenerate_faces());m.update_faces(m.unique_faces());m.remove_unreferenced_vertices();m.fix_normals()
 np.savez(W/(n+'.npz'),v=m.vertices,t=m.faces)
 data['parts'][n]=dict(g=g,role='skin',vol=v.Volume(),bounds=m.bounds.flatten().tolist(),mat=mat)
 a.add(v,name=n,color=cq.Color('#'+data['palette'][mat]))
 if printable:
  m.export(D/(n+'.stl'));m=trimesh.load(D/(n+'.stl'))
  assert m.is_watertight and m.volume>0,(n,m.is_watertight)
  cq.exporters.export(v,str(D/(n+'.step')))
 print(n,round(v.Volume()),flush=True)
# Top mount. Clear Ø52.8 boot, keep 0.5 under boot and 0.1 under roof.
lug=[(x,y)for x in (-4,14)for y in (-33,33)]
deck=old('Dock').cut(*[rod(x,y,52.5,2.35,5)for x,y in lug])
replace('Dock',deck,'base','porcelain')
yaw=old('YawSeat').intersect(rod(0,0,53,51.5,10))
for x,y in lug:
 k=y/33
 yaw=yaw.fuse(box(x,k*10,51.1,6.2,4,5.8,.6),box(x,k*22.1,48.7,6.2,28,3.6,1.5),rod(x,y,49.1,6.4,4.4)).cut(rod(x,y,49.5,1.7,7))
replace('YawSeat',yaw,'base')
# Yaw adapter flange. Home-position cable cutout; two matched pilot points. Join after mounting horn.
replace('YawHorn',rod(0,0,56.0,6,4.2).fuse(box(0,0,58.9,20,5.6,1.6,2.6)).cut(*[rod(x,0,59,1.7,4)for x in [-7.5,7.5]]),'pan','metal',False)
bolts=[(x,y)for x in (-14,14)for y in (-12,12)]
seam=rod(0,0,60.9,51,2.4).cut(box(-13,6,61,9,9,7,1.5),rod(0,0,61,4.8,6),*[rod(x,0,61,2.3,6)for x in [-7.5,7.5]])
# Move cable exit away from fastener.
for x,y in bolts:
 seam=seam.fuse(rod(x,y,62.25,5,2.1)).cut(rod(x,y,61.6,1.7,7))
replace('Seam',seam,'pan','black')
# One-piece column, annular drum, bolt-access deck and bearing.
stem=old('Stem').fuse(old('Cap'),old('Shoulder'),rod(0,0,63.8,51,3.1).cut(rod(0,0,63.8,44,5)),box(-2,-3.4,66.1,7,1.9,2,.35))
for x,y in bolts:
 stem=stem.fuse(rod(x,y,64.6,5.3,2.4)).cut(rod(x,y,65.8,2.35,9))
# Pitch adapter. Axial Ø2.5 pilot for M3, and Ø2.3 pair at ±7.5 for horn arms.
stem=stem.cut(box(4,0,110,8,25,22)).fuse(rod(-4.1,0,110,13,8.2,'X'),rod(-1.25,0,110,21,2.5,'X')).cut(rod(-5.4,0,110,2.5,9.4,'X'),*[rod(-1.5,y,110,2.3,8,'X')for y in [-7.5,7.5]])
for n in ['Hub','Cap','Shoulder','PanDrum','PanAccent']:drop(n)
replace('Stem',stem)
replace('TiltSpline',rod(4.9,0,110,6,5.8,'X').fuse(box(1,0,110,2,20,5.6,2.5,'X')).cut(*[rod(1,y,110,1.7,4,'X')for y in [-7.5,7.5]]),'pan','metal',False)
# Spacer 12 mm plus 1.5 mm total washer allowance. Screw represented without threads.
replace('Idler',rod(-14.9,0,110,3,25,'X').fuse(rod(-28.8,0,110,5.5,2.8,'X')),'pan','metal',False)
replace('IdlerSpacer',rod(-14.95,0,110,7.8,12,'X').cut(rod(-14.95,0,110,3.4,14,'X')))
# Retain servo support rails. Extend the ear ends; tapped faces under servo ears.
seat=old('TiltSeat').fuse(box(7.3,0,104.7,2.7,16,32.6,1,'X')).cut(box(7.3,0,104.7,8,13.1,23.4,.7,'X'),*[rod(7.3,0,104.7+k*13.7,1.7,8,'X')for k in (-1,1)])
# Accessible outside-in aligned flange screws. 0.20 mm gap on both sides.
idler=old('IdlerSeat'); shell=old('Cowl')
for sign in [-1,1]:
 y=sign*10.2
 seat=seat.fuse(rod(41.4,y,104.7,2.65,5.8,'X')).cut(rod(39.8,y,104.7,1.7,10,'X'))
 shell=shell.cut(rod(46,y,104.7,2.35,9,'X'),rod(48,y,104.7,4.6,3.2,'X'))
 y=sign*5.4
 idler=idler.fuse(rod(-41.6,y,110,2.65,6.4,'X')).cut(rod(-40,y,110,1.7,11,'X'))
 shell=shell.cut(rod(-46,y,110,2.35,9,'X'),rod(-48,y,110,4.6,3.2,'X'))
replace('TiltSeat',seat.cut(box(47.5,0,105,10,40,40)),'head')
replace('IdlerSeat',idler.cut(box(-48,0,110,9,30,30)),'head')
replace('Cowl',shell,'head','porcelain')
# Rear sound path and vents.
replace('SpeakerMesh',old('SpeakerMesh').cut(*[rod(x,29,102+z,1.85,6,'Y')for x in range(-9,10,3)for z in range(-6,7,3)if x*x+z*z<=96]),'head')
for x in [-1,1]:
 n='Vents'+str(x)
 replace(n,old(n).cut(*[box(45*x,k,34,6,2.3,11.5-abs(k-9)*.25,1,'X')for k in range(-5,24,4)]),'base')
# Sleeve has a rear split so it can be fitted after the bearing is printed.
replace('UnderChin',old('UnderChin').cut(box(-2,6,75,1,5,26),box(-2,0,65,30,30,2.7)),'pan','rubber')
proof={}
for n,others in dict(CAM1=['Cowl'],LCD1=['Cowl'],YawSeat=['Dock','YawBoot','YawMotor','Seam','YawHorn'],Seam=['Stem','YawBoot','YawHorn'],Stem=['TiltSpline','TiltMotor','IdlerSeat','TiltSeat','UnderChin','Cowl','P01','IdlerSpacer'],IdlerSpacer=['IdlerSeat','Idler'],TiltSeat=['Cowl','TiltMotor','TiltSpline','P01'],TiltSpline=['TiltMotor','TiltSeat'],Idler=['IdlerSeat'],IdlerSeat=['Cowl','P01']).items():
 for other in others:
  v=old(n).intersect(old(other)).Volume()
  proof[n+'/'+other]=[round(v,5),round(old(n).distance(old(other)),5)]
  if v>.0001:print('CLASH',n,other,v,flush=True)
assert proof['CAM1/Cowl'][1]>=1.5
assert all(q[0]<.0001 for q in proof.values()),proof
(W/'joints.json').write_text(json.dumps(data))
q=F/'step/F2-生产总装.step'
a.export(str(q)); b=cq.Assembly.importStep(str(q));ss=b.toCompound().Solids()
assert len(b.objects)==len(a.objects) and all(t.isValid()for t in ss)
(D/'承力检查.json').write_text(json.dumps(dict(parts=len(b.objects)-1,solids=len(ss),valid=True,overlap_mm3_and_distance_mm=proof),indent=2))
print('FINAL',len(b.objects)-1,len(ss),flush=True)

