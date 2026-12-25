from pathlib import Path
import cadquery as cq, json
F=Path(__file__).resolve().parents[1];origin=F/'step/F2-assembly.step'
a=cq.Assembly.importStep(str(origin))
print(a.name,len(a.objects),list(a.objects.keys())[:18],flush=True)
old=['Talk','ShutterChannel','PrivacyTab','Ridge-1','Ridge0','Ridge1']
assert all(k in a.objects for k in old),list(a.objects.keys())
for key in old:a.remove(key)
for p in sorted((F/'操作件').glob('*.step')):
 shape=cq.importers.importStep(str(p)).val()
 assert shape.isValid()
 a.add(shape,name=p.stem,color=cq.Color('#F49A38'if p.stem.endswith(('Cap','Handle'))else '#343C43'))
dest=F/'step/F2-总装含操作件.step'
a.export(str(dest))
b=cq.Assembly.importStep(str(dest))
assert all(k not in b.objects for k in old)
for p in (F/'操作件').glob('*.step'):assert p.stem in b.objects
assert len(b.objects)==len(a.objects)
solids=b.toCompound().Solids()
assert all(s.isValid()for s in solids)
print('FINAL',len(b.objects)-1,len(solids),flush=True)
(F/'step/操作件总装回读.json').write_text(json.dumps(dict(parts=len(b.objects)-1,solids=len(solids),valid=True,names=sorted(b.objects)),ensure_ascii=False,indent=2),encoding='utf8')

