"""9P lower harness centreline clearance only. Not a fatigue or bend-radius test."""
from verify_9p import all_meshes, matrix, body, root, fcl, np, json, trimesh

def run(meshes,relief=False):
    static='YawSeat YawBoot YawMotor Dock'.split()
    moving='Seam YawHorn Stem UnderChin'.split()
    models={k:body(meshes[k]) for k in static+moving}
    gap={}
    spans=[]
    for angle in range(-60,61):
        rot=matrix(0,angle)
        def turn(x,y,z):
            return (rot@[x,y,z,1])[:3]
        for k in moving:
            models[k].setTransform(fcl.Transform(rot[:3,:3],np.zeros(3)))
        # Approach YawSeat through the fixed window. The arc is BELOW Seam.
        # Travel in the gap above Seam and turn UP through the central slot.
        line=[np.array([-13,6,46]),np.array([-13,6,57.75])]
        for a in np.linspace(0,angle,13)[1:]:
            line.append((matrix(0,a)@[-13,6,57.75,1])[:3])
        if relief:
            line.extend([turn(-13,6,61),turn(-12.5,5.8,63),turn(-11,5.3,64.14),
                         turn(-9.5,4.8,64.14),turn(-6,3.3,64.14),turn(-3,2.9,64.2),
                         turn(-2,2.9,65.1),turn(-2,2.9,86)])
        else:
            line.extend([turn(-13,6,61.6),turn(-12.3,6,63.42),turn(-8,6,63.42),
                         turn(-4.8,4.3,63.42),turn(-2,3,64.3),turn(-2,3,86)])
        spans.append(round(float(sum(np.linalg.norm(b-a) for a,b in zip(line,line[1:]))),3))
        for i,(a,b) in enumerate(zip(line,line[1:])):
            length=np.linalg.norm(b-a)
            if length<1e-6: continue
            R=trimesh.geometry.align_vectors([0,0,1],(b-a)/length)
            cyl=fcl.CollisionObject(fcl.Capsule(.05,length),fcl.Transform(R[:3,:3],(a+b)/2))
            for k,obj in models.items():
                d=fcl.distance(cyl,obj,fcl.DistanceRequest(),fcl.DistanceResult())
                d=round(float(d+.05),3) if d>=0 else 0
                if k not in gap or d<gap[k][0]: gap[k]=[d,angle,i]
    return dict(radius_mm_yaw_deg_segment=gap,min_span_mm=min(spans),max_span_mm=max(spans))

def variant(meshes):
    from verify_9p import loadstep,step
    from OCP.BRepAlgoAPI import BRepAlgoAPI_Cut
    from OCP.BRepPrimAPI import BRepPrimAPI_MakeCylinder,BRepPrimAPI_MakeBox
    from OCP.gp import gp_Pnt,gp_Dir,gp_Ax2
    from OCP.BRepCheck import BRepCheck_Analyzer
    from OCP.StlAPI import StlAPI_Writer
    from OCP.STEPControl import STEPControl_Writer,STEPControl_AsIs
    from OCP.IFSelect import IFSelect_RetDone
    from OCP.BRepMesh import BRepMesh_IncrementalMesh
    folder=root/'mechanical/9P-fit'
    folder.mkdir(exist_ok=True)
    stem=next(s for a,b,s in loadstep(step) if a=='Stem')
    # A rounded slot in the cap, below the shaft and behind its attachment.
    for x,y in [(-11.8,4.45),(-6.8,4.45)]:
        cutter=BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x,y,62.2),gp_Dir(0,0,1)),3.4,4.38).Shape()
        stem=BRepAlgoAPI_Cut(stem,cutter).Shape()
    stem=BRepAlgoAPI_Cut(stem,BRepPrimAPI_MakeBox(gp_Pnt(-11.8,1.05,62.2),5,6.8,4.38).Shape()).Shape()
    assert BRepCheck_Analyzer(stem).IsValid()
    w=STEPControl_Writer()
    assert w.Transfer(stem,STEPControl_AsIs)==IFSelect_RetDone
    assert w.Write(str(folder/'Stem-route.step'))==IFSelect_RetDone
    BRepMesh_IncrementalMesh(stem,.012,False,.10,False)
    output=folder/'Stem-route.stl'
    writer=StlAPI_Writer()
    writer.ASCIIMode=False
    assert writer.Write(stem,str(output))
    part=trimesh.load_mesh(output)
    assert part.is_volume and part.body_count==1
    baseline=meshes['Stem']
    assert np.allclose(part.bounds,baseline.bounds,atol=.05)
    assert 0<baseline.volume-part.volume<.05*baseline.volume
    # Use the reloaded print, including its triangulation, for the second run.
    meshes['Stem']=part
    return round(float(baseline.volume-part.volume),3)

if __name__=='__main__':
    meshes=all_meshes()
    result={'original':run(meshes)}
    result['removed_mm3']=variant(meshes)
    result['relief']=run(meshes,True)
    assert min(d[0] for d in result['relief']['radius_mm_yaw_deg_segment'].values())>=1.9
    print(result)
    (root/'mechanical/9P-cable.json').write_text(json.dumps(result,indent=2)+'\n')
