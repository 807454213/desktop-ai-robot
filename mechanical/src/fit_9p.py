"""Optional, separate 9P alignment gauge and removable optical flag template. Units mm."""
from pathlib import Path
from OCP.BRepAlgoAPI import BRepAlgoAPI_Cut, BRepAlgoAPI_Fuse
from OCP.BRepPrimAPI import BRepPrimAPI_MakeBox, BRepPrimAPI_MakeCylinder
from OCP.gp import gp_Pnt,gp_Dir,gp_Ax2
from OCP.BRepCheck import BRepCheck_Analyzer
from OCP.StlAPI import StlAPI_Writer
from OCP.BRepMesh import BRepMesh_IncrementalMesh
from OCP.STEPControl import STEPControl_Writer, STEPControl_AsIs
from OCP.IFSelect import IFSelect_RetDone
import trimesh
import numpy as np

folder=Path(__file__).resolve().parents[1]/'9P-fit'
folder.mkdir(exist_ok=True)
def box(x,y,z,l,w,h):
    return BRepPrimAPI_MakeBox(gp_Pnt(x,y,z),l,w,h).Shape()
def cylinder(x,y,z,d,h):
    return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x,y,z),gp_Dir(0,0,1)),d/2,h).Shape()


outer=box(-42,-24,0,84,48,1.6)
frame=BRepAlgoAPI_Cut(outer,box(-35,-17,-1,70,34,4)).Shape()
for x in [-38.28,38.28]:
    for y in [-20,20]:
        frame=BRepAlgoAPI_Fuse(frame,cylinder(x,y,1.5,2.8,1.35)).Shape()
# Notch identifies top side. Test left-to-right holes with sample fasteners before assembly.
frame=BRepAlgoAPI_Cut(frame,box(-2,22,-.5,4,3,3)).Shape()
for x,d in zip([-26,-13,0,13,26],[1.7,2.3,2.6,3.25,3.4]):
    frame=BRepAlgoAPI_Cut(frame,cylinder(x,-20,-1,d,4)).Shape()
assert BRepCheck_Analyzer(frame).IsValid()
w=STEPControl_Writer()
assert w.Transfer(frame,STEPControl_AsIs)==IFSelect_RetDone
assert w.Write(str(folder/'9P-gauge.step'))==IFSelect_RetDone
BRepMesh_IncrementalMesh(frame,.012,False,.1,False)
stl=folder/'9P-gauge.stl'
writer=StlAPI_Writer()
writer.ASCIIMode=False
assert writer.Write(frame,str(stl))
mesh=trimesh.load_mesh(stl)
assert mesh.is_volume and mesh.body_count==1 and np.allclose(mesh.extents,[84,48,2.85])
ring=mesh.vertices[mesh.vertices[:,2]>2.84]
for x in [-38.28,38.28]:
    for y in [-20,20]:
        pts=ring[(ring[:,0]*x>0)&(ring[:,1]*y>0),:2]
        assert len(pts)>40 and np.allclose(np.linalg.norm(pts-[x,y],axis=1),1.4,atol=.01)
print('Gauge STL mm / cc',mesh.extents,round(mesh.volume/1000,3))
# Cover sits on the OUTSIDE only. Flat opaque scrap with a removable hinge ABOVE the hole.
assert 7.95-4.375>3 and 7.95+4.375<15.5<17.7 and (15-8.75)/2>3
