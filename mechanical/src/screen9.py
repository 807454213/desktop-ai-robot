"""9P variant. Run with the project's CadQuery 2.8 environment. Original production files are inputs only."""
from pathlib import Path
import cadquery as cq, json, zipfile, trimesh, io
F=Path(__file__).resolve().parents[2]
D=F/'9P';D.mkdir(exist_ok=True)
S=D/'STEP';S.mkdir(exist_ok=True)
T=D/'STL';T.mkdir(exist_ok=True)
a=cq.Assembly.importStep(str(F/'结构/step/F2-生产总装.step'))
def block(x,y,z,w,d,h,r=0):
 b=cq.Workplane().box(w,d,h)
 if r:b=b.edges('|Y').fillet(r)
 return b.val().translate((x,y,z))
def rod(x,z,y1,y2,d):
 return cq.Solid.makeCylinder(d/2,y2-y1,(x,y1,z),(0,1,0))
def shape(n):return a.objects[n].toCompound()
def replace(n,q,color,stl=True):
 assert q.isValid() and len(q.Solids())==1,n
 if n in a.objects:a.remove(n)
 a.add(q,name=n,color=cq.Color(color))
 cq.exporters.export(q,str(S/(n+'.step')))
 if stl:q.exportStl(str(T/(n+'.stl')),tolerance=.012,angularTolerance=.10)
X,Z=3.8,107.2
# Origin offset estimated from vendor drawing. Pads on non-viewing rim.
front=-34.37;back=front+4.4
pcb=block(X,back-.75,Z,81.28,1.5,54.74,.6)
lcd=block(X,front+1.45,Z,70.2,2.9,51,.3)
for i in range(9):pcb=pcb.cut(rod(X-38.9,Z+(i-4)*2.54,-32,-29,1.05))
clips=[]
for s in (-1,1):
 for up in (-1,1):
  x=X+s*38.28;z=Z+up*20
  bx=s*43.8;bz=120 if up>0 else 95
  pcb=pcb.cut(rod(x,z,-32,-29,3.4))
  old='LCDClip'+str(s*44.2)+'_'+str(float(120 if up>0 else 90))
  a.remove(old)
  # Flat back, print on y-max face. A boss locates each PCB hole.
  ax1=min(x-2.25,bx-2.6);ax2=max(x+2.25,bx+2.6)
  low=min(z-2.6,bz-2.6);hi=max(z+2.6,bz+2.6)
  ax1=max(-46.34,ax1);ax2=min(46.34,ax2)
  arm=block((ax1+ax2)/2,-20.5,(low+hi)/2,ax2-ax1,2.2,hi-low,1.35)
  shoulder=rod(x,z,back,-21.45,4.45)
  pin=rod(x,z,back-1.25,back+.05,2.8)
  clip=arm.fuse(shoulder,pin).cut(rod(bx,bz,-26,-18,2.3)).clean()
  n='Clip'+('L' if s<0 else 'R')+('T' if up>0 else 'B')
  replace(n,clip,'#EDA745');clips.append(n)
replace('LCD1',pcb.fuse(lcd).clean(),'#237483',False)
cowl=shape('Cowl')
pocket=block(X,-31.925,Z,82.18,5.65,55.8,.25)
# Replace the four tapped lands with wider pads for M2 heads.
for side in (-1,1):
 for oldz,newz in [(90,95),(120,120)]:
  hz=(oldz+newz)/2
  land=block(side*44.5,-23.65,hz,5.6,4.1,5.0+newz-oldz,.8)
  # outermost point 47.3 remains in the existing wall
  cowl=cowl.fuse(land).cut(rod(side*43.8,newz,-26,-21,1.7))
  # The old bore is contained in the added land.

q=cowl.cut(pocket,rod(X+38.28,Z-20,-30,-21.59,5.25)).clean()
print('Cowl removed',cowl.Volume()-q.Volume(),flush=True)
replace('Cowl',q,'#EFE8DE')
out=S/'F2-9P.step'
a.export(str(out))
b=cq.Assembly.importStep(str(out))
parts={n:o.toCompound() for n,o in b.objects.items() if o!=b and n!=b.name}
solids=b.toCompound().Solids()
assert len(parts)==73 and all(s.isValid() for s in solids)
report=dict(parts=len(parts),solids=len(solids),hits={},gap_mm={},stl={})
for n in clips+['LCD1']:
 v=parts[n];r=v.BoundingBox()
 for m,o in parts.items():
  if n==m:continue
  t=o.BoundingBox()
  if any(getattr(t,k+'min')>getattr(r,k+'max')+1.5 or getattr(t,k+'max')<getattr(r,k+'min')-1.5 for k in 'xyz'):continue
  dist=v.distance(o);report['gap_mm'][n+'-'+m]=round(dist,4)
  if dist<1e-5:
   vol=v.intersect(o).Volume()
   if vol>1e-5:report['hits'][n+'-'+m]=vol
print(report,flush=True)
assert not report['hits']
with zipfile.ZipFile(F/'生产/F2-打印件.zip') as src,zipfile.ZipFile(D/'F2-9P-32件打印.zip','w',zipfile.ZIP_DEFLATED) as dst:
 for n in src.namelist():
  if n.endswith('.txt'):
   txt=src.read(n).decode('utf-8-sig').replace('F2-生产总装.step','STEP/F2-9P.step').replace('F2-打印件.zip','F2-9P-32件打印.zip')
   dst.writestr(n,('9P 版。ClipLT/LB/RT/RB 按正视方向，背面朝下，定位柱向上。先装屏再封面盖。详见 9P/README.md。\n'+txt).encode('utf-8-sig'))
  elif not Path(n).name.startswith(('LCDClip','Cowl.')):dst.writestr(n,src.read(n))
 for n in clips+['Cowl']:dst.write(T/(n+'.stl'),'主件/'+n+'.stl')
with zipfile.ZipFile(D/'F2-9P-32件打印.zip') as z:
 for n in z.namelist():
  if not n.endswith('.stl'):continue
  m=trimesh.load(io.BytesIO(z.read(n)),file_type='stl')
  report['stl'][n]=[m.is_watertight,round(float(m.volume),3)]
  assert m.is_watertight and m.volume>0,n
assert len(report['stl'])==32
(D/'回读.json').write_text(json.dumps(report,ensure_ascii=False,indent=2,default=bool),encoding='utf8')
print('PASS',flush=True)
