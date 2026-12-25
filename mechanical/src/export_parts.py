from pathlib import Path
import numpy as np, trimesh, json
import cadquery as cq
P=Path(__file__).resolve().parents[1];W=P/'.work';out=P/'stl';out.mkdir(exist_ok=True)
m=json.loads((W/'model.json').read_text())
# Supplementary parts from the same BREP tessellations used for the assembly.
# Primary STL is direct STEP-derived export. These parts can be printed or fabricated in soft materials.
extras=['YawBoot','PanDrum','PanAccent','UnderChin','Shoulder','Seam','FrontBadge','SoleReturn','RearCabinet','SpeakerMesh','Talk','ShutterChannel','PrivacyTab','LensRim','Trim','Vents-1','Vents1']
for name in extras:
 with np.load(W/(name+'.npz')) as a:
  mesh=trimesh.Trimesh(vertices=a['v'],faces=a['t'],process=True)
  mesh.fix_normals()
  mesh.export(out/(name+'.stl'))
# Check watertightness, connectivity, and signed volume on the saved file.
proof={}
for path in sorted(out.glob('*.stl')):
 mesh=trimesh.load(path,force='mesh',process=True)
 mesh.fix_normals()
 if not mesh.is_watertight and path.name=='RearCover.stl':
  mesh.merge_vertices(digits_vertex=6)
  mesh.update_faces(mesh.nondegenerate_faces())
  mesh.update_faces(mesh.unique_faces())
  mesh.remove_unreferenced_vertices()
  mesh.fix_normals()
  mesh.export(path)
  mesh=trimesh.load(path,force='mesh',process=True)
 proof[path.name]={'watertight':bool(mesh.is_watertight),'bodies':len(mesh.split(only_watertight=False)),'volume_mm3':round(float(mesh.volume),3),'bbox_mm':[round(float(x),3) for x in mesh.extents]}
print('STL',len(proof),'pass',sum(v['watertight'] and v['volume_mm3']>0 for v in proof.values()))
(P/'step'/'STL检查.json').write_text(json.dumps(proof,indent=2),encoding='utf8')
assert all(v['watertight'] and v['volume_mm3']>0 for v in proof.values()),[n for n,v in proof.items() if not v['watertight'] or v['volume_mm3']<=0]
# Standalone PC visor CNC pattern derived from the same geometry as form.py.
glass=cq.Workplane().box(95,1.0,69).edges('|Y').fillet(6.7).edges('not |Y').fillet(.46).val().translate((0,-36.25,113))
hole=cq.Solid.makeCylinder(8.75/2,6,(0,-38.5,139.55),(0,1,0))
glass=glass.cut(hole)
assert glass.isValid()
cq.exporters.export(glass,str(P/'step'/'Glass-PC-1mm.step'))
