from pathlib import Path
import json,numpy as np,trimesh
F=Path(__file__).resolve().parents[1]; W=F/'.work'
d=json.loads((W/'model.json').read_text())
for n in ['Talk','ShutterChannel','PrivacyTab','Ridge-1','Ridge0','Ridge1']:d['parts'].pop(n)
for p in (F/'操作件').glob('*.stl'):
 m=trimesh.load(p)
 np.savez(W/(p.stem+'.npz'),v=m.vertices,t=m.faces)
 d['parts'][p.stem]=dict(mat='honey' if p.stem.endswith(('Cap','Handle'))else 'shadow',g='head',role='skin',vol=m.volume,bounds=m.bounds.flatten().tolist())
(W/'controls.json').write_text(json.dumps(d,indent=2))

