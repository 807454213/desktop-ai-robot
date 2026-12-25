import numpy as np,json,fcl,math,itertools
from pathlib import Path
F=Path(__file__).resolve().parents[1];W=F/'.work'
m=json.loads((W/('joints.json' if '--joints' in __import__('sys').argv else 'controls.json' if '--controls' in __import__('sys').argv else 'model.json')).read_text())
def load(n):
    a=np.load(W/(n+'.npz'))
    bv=fcl.BVHModel();bv.beginModel(len(a['v']),len(a['t']));bv.addSubModel(a['v'],a['t'].astype(np.int32));bv.endModel()
    return fcl.CollisionObject(bv)
parts={n:load(n) for n,p in m['parts'].items() if p['role']!='pixel'}
groups={g:[n for n in parts if m['parts'][n]['g']==g] for g in ['head','pan','base']}
def rotate(a,axis,pole):
    c=math.cos(math.radians(a));s=math.sin(math.radians(a))
    r=np.array([[1.,0,0],[0,c,-s],[0,s,c]]) if axis=='x' else np.array([[c,-s,0],[s,c,0],[0,0,1.]])
    p=np.array([0.,0,pole]);return r,p-r@p
def hit(a,b):return fcl.collide(parts[a],parts[b],fcl.CollisionRequest(),fcl.CollisionResult())>0
same={g:[(a,b) for a,b in itertools.combinations(group,2) if hit(a,b)] for g,group in groups.items()}
print('same group surface contacts',same)
bad={};span={}
for t in range(-20,31):
    r,p=rotate(-t,'x',m['h'])
    for a in groups['head']:
        parts[a].setTransform(fcl.Transform(r,p))
        for b in groups['pan']+['YawBoot','Dock']:
            if hit(a,b):bad.setdefault(a+'/'+b,[]).append(t)

panbad={}
for angle in range(-60,61):
    r,p=rotate(angle,'z',0)
    for a in groups['pan']:
        parts[a].setTransform(fcl.Transform(r,p))
        for b in groups['base']:
            if hit(a,b):panbad.setdefault(a+'/'+b,[]).append(angle)
# Minimum height is invariant under rotation about world Z. Conservative bounds from part vertices.
vs=np.concatenate([np.load(W/(a+'.npz'))['v'] for a in groups['head']])
def lowest(t):
    r,p=rotate(-t,'x',m['h'])
    return float(np.min(vs@r[2]+p[2]))
zmin=min(lowest(t) for t in range(-20,31))
zmax=max(m['parts'][a]['bounds'][5] for a in groups['base'])
print('tilt hits', bad,'yaw hits',panbad,'z clearance lower bound',zmin-zmax)
(F/'step'/'旋转包络检查.json').write_text(json.dumps({'units':'mm, degrees','head_pitch_deg':[-20,30,1],'pan_yaw_deg':[-60,60,1],'relative_to':'head vs pan/yaw boot/dock, pan vs base. Head vs base also bounded by Z. Triangle contact only. No harness, deformation, tolerance or internal containment test.','surface_contacts':bad,'yaw_contacts':panbad,'head_base_z_gap':round(zmin-zmax,3),'same_group_including_mating_faces':same},indent=2),encoding='utf8')

