"""Discrete service removal of modeled parts. Fasteners removed first."""
from pathlib import Path
import fcl, numpy as np,json,itertools
F=Path(__file__).resolve().parents[1]
W=F/'.work'
meta=json.loads((W/('joints.json' if '--joints' in __import__('sys').argv else 'controls.json' if '--controls' in __import__('sys').argv else 'model.json')).read_text())
def mesh(n):
    a=np.load(W/(n+'.npz'))
    b=fcl.BVHModel()
    b.beginModel(len(a['v']),len(a['t']))
    b.addSubModel(a['v'],a['t'].astype(np.int32))
    b.endModel()
    return fcl.CollisionObject(b)
def sweep(moving,fixed,vector,n=60):
    lhs={a:mesh(a) for a in moving}
    rhs={b:mesh(b) for b in fixed}
    hits={}
    for t in np.arange(.5,n+.01,.5):
        for a,x in lhs.items():
            x.setTransform(fcl.Transform(np.eye(3),np.asarray(vector)*t))
            for b,y in rhs.items():
                if fcl.collide(x,y,fcl.CollisionRequest(),fcl.CollisionResult())>0:
                    hits.setdefault(f'{a}/{b}',[]).append(t)
    return hits
output={
    'rear_cover_plus_y':sweep(['RearCover'],['Cowl','P01','U12','TiltMotor','TiltSeat','IdlerSeat','LCD1','CAM1','Stem'],[0,1,0]),
    'base_tray_plus_components_minus_z':sweep(['BaseTray','Foot','Hatch','SoleReturn','P02','J4_XA_mated','Pack'],['Dock','YawBoot','YawSeat','YawMotor','SW1_body','SW1_terminals'],[0,0,-1]),
    'pack_only_minus_z_after_hatch_removed':sweep(['Pack'],['BaseTray','Dock'],[0,0,-1],35)
}
(F/'step'/'拆装抽拉检查.json').write_text(json.dumps(output,indent=2),encoding='utf8')
print({key:{k:[min(v),max(v)] for k,v in result.items()} for key,result in output.items()})
