from pathlib import Path
from OCP.STEPCAFControl import STEPCAFControl_Reader
from OCP.XCAFDoc import XCAFDoc_DocumentTool
from OCP.TDocStd import TDocStd_Document
from OCP.TCollection import TCollection_ExtendedString
from OCP.TDataStd import TDataStd_Name
from OCP.TDF import TDF_LabelSequence,TDF_Label
from OCP.IFSelect import IFSelect_RetDone
from OCP.BRepMesh import BRepMesh_IncrementalMesh
from OCP.BRep import BRep_Tool
from OCP.TopExp import TopExp_Explorer
from OCP.TopAbs import TopAbs_FACE,TopAbs_REVERSED
from OCP.TopoDS import TopoDS
from OCP.TopLoc import TopLoc_Location
import numpy as np, json, sys, os
def name(label):
 a=TDataStd_Name()
 return a.Get().ToExtString() if label.FindAttribute(TDataStd_Name.GetID_s(),a) else ''
def loadstep(path):
 doc=TDocStd_Document(TCollection_ExtendedString('BinXCAF'))
 tool=XCAFDoc_DocumentTool.ShapeTool_s(doc.Main())
 r=STEPCAFControl_Reader()
 assert r.ReadFile(str(path))==IFSelect_RetDone and r.Transfer(doc)
 free=TDF_LabelSequence(); tool.GetFreeShapes(free)
 root=free.Value(1)
 def children(l):
  seq=TDF_LabelSequence()
  tool.GetComponents_s(l,seq)
  for i in range(1,seq.Length()+1):
   e=seq.Value(i)
   target=TDF_Label()
   tool.GetReferredShape_s(e,target)
   yield e,target
 for e,t in children(root):
  yield name(e),name(t),tool.GetShape_s(e)

import zipfile, io, hashlib, trimesh, fcl
root=Path(__file__).resolve().parents[2]
step=root/'mechanical/F2-9P.step'
cache=root/'host/.build/geometry'
cache.mkdir(parents=True,exist_ok=True)
def mesh(shape):
 BRepMesh_IncrementalMesh(shape,.035,False,.18,True)
 ex=TopExp_Explorer(shape,TopAbs_FACE)
 v=[];f=[]
 while ex.More():
  face=TopoDS.Face_s(ex.Current()); loc=TopLoc_Location()
  tri=BRep_Tool.Triangulation_s(face,loc)
  if tri:
   x=loc.Transformation()
   off=len(v)-1
   v.extend(tri.Node(i).Transformed(x).Coord() for i in range(1,tri.NbNodes()+1))
   fs=np.array([tri.Triangle(i).Get() for i in range(1,tri.NbTriangles()+1)],dtype=int)+off
   f.extend(fs[:,::-1] if face.Orientation()==TopAbs_REVERSED else fs)
  ex.Next()
 return trimesh.Trimesh(v,f)
def all_meshes():
 file=cache/(hashlib.sha256(step.read_bytes()).hexdigest()+'.npz')
 if not file.exists():
  data={}
  for a,b,s in loadstep(step):
   key=a
   assert key and key+'@v' not in data,(a,b)
   m=mesh(s)
   data[key+'@v']=m.vertices
   data[key+'@f']=m.faces
  np.savez(file,**data)
 with np.load(file,allow_pickle=False) as data:
  return {k[:-2]:trimesh.Trimesh(data[k],data[k[:-1]+'f'],process=False) for k in data.files if k.endswith('@v')}

base=set('Foot BaseTray FrontBadge Accent0 Accent1 Accent2 SoleReturn Hatch IoPlug PlugInsert SW1_locknut SW1_bushing SW1_lever SW1_body SW1_terminals Lightpipe P02 J4_XA_mated Pack YawMotor YawBoot Dock YawSeat Vents-1 Vents1'.split())
pan=set('YawHorn Seam Stem TiltSpline Idler IdlerSpacer UnderChin'.split())
def matrix(p=0,y=0):
 return (trimesh.transformations.rotation_matrix(np.radians(y),[0,0,1]) @
         trimesh.transformations.rotation_matrix(np.radians(-p),[1,0,0],[0,0,110]))
def body(m):
 b=fcl.BVHModel()
 b.beginModel(len(m.faces),len(m.vertices))
 b.addSubModel(np.array(m.vertices),np.array(m.faces,dtype=np.int32))
 b.endModel()
 return fcl.CollisionObject(b)
def scan(meshes):
 bodies={k:body(m) for k,m in meshes.items()}
 head=meshes.keys()-base-pan
 bounds={k:m.bounds for k,m in meshes.items()}
 hits={}; closest={}
 def pairs(moving,static,p,y):
  mat=matrix(p,y)
  for n in sorted(moving):
   q=meshes[n].vertices@mat[:3,:3].T+mat[:3,3]
   lo,hi=q.min(0),q.max(0)
   bodies[n].setTransform(fcl.Transform(mat[:3,:3],mat[:3,3]))
   for other in sorted(static):
    if np.maximum(bounds[other][0]-hi,lo-bounds[other][1]).max()>1: continue
    key=n+'/'+other
    a,b=bodies[n],bodies[other]
    if fcl.collide(a,b,fcl.CollisionRequest(),fcl.CollisionResult()):
     hits.setdefault(key,[]).append([p,y])
    elif key not in hits:
     d=fcl.distance(a,b,fcl.DistanceRequest(),fcl.DistanceResult())
     if d<closest.get(key,[1])[0]: closest[key]=[round(d,5),p,y]
 for y in range(-60,61): pairs(pan,base,0,y)
 # Pitch checks use the local yaw frame, so reset all pan members.
 for n in pan: bodies[n].setTransform(fcl.Transform())
 top=max(bounds[k][1,2] for k in base)
 margin=1e6
 for p in range(-20,31):
  pairs(head,pan,p,0)
  mat=matrix(p)
  # Yaw preserves Z: this inequality covers every yaw, including fractional angles.
  h=min(float((m.vertices@mat[2,:3]+mat[2,3]).min()) for k,m in meshes.items() if k in head)
  margin=min(margin,h-top)
  if h<=top+1:
   for y in range(-60,61): pairs(head,base,p,y)
 for k in hits: closest.pop(k,None)
 return dict(contacts={k:[len(v),v[0],v[-1]] for k,v in hits.items()},near=closest,headBaseZ=round(margin,3))

def prints(meshes):
 results={}
 with zipfile.ZipFile(root/'mechanical/F2-9P-32件打印.zip') as z:
  for file in z.namelist():
   if not file.lower().endswith('.stl'): continue
   k=Path(file).stem
   m=trimesh.load_mesh(io.BytesIO(z.read(file)),file_type='stl')
   results[k]=dict(watertight=bool(m.is_watertight),cc=round(float(m.volume)/1000,3),
     extentError=round(float(np.max(abs(np.sort(m.extents)-np.sort(meshes[k].extents)))),4))
 assert len(results)==32
 return results

def balance(meshes,parts):
 # Scenario weights, not measured part specifications. Convex hull of contact patches.
 from scipy.spatial import ConvexHull
 foot=meshes['Foot'].vertices
 hull=ConvexHull(foot[foot[:,2]<.04,:2])
 weights=dict(Foot=9,P01=14,P02=24,YawMotor=14,TiltMotor=14,LCD1=25,Speaker1511=3,
              Glass=7,CAM1=2,SW1_body=7,Idler=2)
 answer=[]
 for pack in (0,50):
  for density in (.65,1.2):
   grams={**weights,**{k:v['cc']*density for k,v in parts.items()},'Pack':pack}
   def moment(keys):
    return sum((np.r_[meshes[n].center_mass,1.]*w for n,w in grams.items() if n in keys),start=np.zeros(4))
   b=moment(base); a=moment(pan); h=moment(meshes.keys()-base-pan)
   head_center=h[:3]/h[3]
   # Only gravity about the pitch axle. No cable friction, inertia or motor preload.
   holding=max(abs(float((matrix(p)@h)[1])) for p in range(-20,31))*.00980665
   worst=[90]
   for p in range(-20,31):
    for y in range(-60,61):
     v=b+matrix(0,y)@(a+matrix(p,0)@h)
     center=v[:3]/v[3]
     gap=-np.max(hull.equations@np.r_[center[:2],1])
     angle=float(np.degrees(np.arctan2(gap,center[2])))
     if angle<worst[0]: worst=[angle,p,y,round(float(gap),2),center.round(2).tolist()]
   answer.append(dict(pack=pack,density=density,head_g=round(float(h[3]),2),
                      head_mm=head_center.round(3).tolist(),holding_mNm=round(holding,3),g=round(float(v[3]),1),tipDeg=round(worst[0],2),
                      pitch=worst[1],yaw=worst[2],margin=worst[3],cg=worst[4]))
 return answer

def viewer(meshes):
 import base64,gzip,struct
 data=[]
 for k,m in meshes.items():
  target=len(m.faces) if k in ('Dock','Cowl','RearCover') else (4400 if k in ('Stem','BaseTray','Glass','Trim','Foot','YawSeat') else 1350)
  if len(m.faces)>target: m=m.simplify_quadric_decimation(face_count=target)
  v=np.rint(m.vertices*100).astype('<i2')
  f=np.array(m.faces,dtype='<u2')
  assert len(v)<65536 and f.max()<len(v)
  raw=v.tobytes()+f.tobytes()
  data.append([k,0 if k in base else 1 if k in pan else 2,len(v),base64.b64encode(raw).decode()])
 payload=base64.b64encode(gzip.compress(json.dumps(data,separators=(',',':')).encode(),mtime=0)).decode()
 (root/'host/src/web/model.js').write_text('// F2-9P.step · verify_9p.py · display mesh only\nwindow.robotMesh="'+payload+'";\n',encoding='utf-8')

def cable():
 # Lower bound on free span variation at the moving guide. NOT a routed flex simulation.
 def envelope(anchor,guide,angles,tilt):
  spans=[]
  for angle in angles:
   T=matrix(angle,0) if tilt else matrix(0,angle)
   spans.append(float(np.linalg.norm((T@np.r_[guide,1])[:3]-anchor)))
  return [round(k,2) for k in (min(spans),max(spans),max(spans)-min(spans))]
 return dict(yaw=envelope([-13,6,47],[-13,6,61],range(-60,61),False),
             pitch=envelope([-2,0,80],[-10,8,122],range(-20,31),True),
             screenHoleDelta={str(rate):round(76.56*rate/100,3) for rate in [.2,.4,.6]},
             cableAperture={str(d):round((9-d)/2,2) for d in [4,6,8]})

if __name__=='__main__':
 m=all_meshes()
 assert len(m)==73
 files=prints(m)
 report=dict(step=hashlib.sha256(step.read_bytes()).hexdigest(),scan=scan(m),
             stls=files,weights=balance(m,files),tolerance=cable())
 print(report['scan'],report['weights'],report['tolerance'])
 print({k:v for k,v in files.items() if not v['watertight'] or v['extentError']>.1})
 (root/'mechanical/9P-check.json').write_text(json.dumps(report,indent=2,ensure_ascii=False)+'\n',encoding='utf-8')
 if '--viewer' in sys.argv: viewer(m)
 if report['scan']['contacts'] or any(not v['watertight'] or v['cc']<=0 or v['extentError']>.1 for v in files.values()):
  raise SystemExit('Review collisions or print geometry')
