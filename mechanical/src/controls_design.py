from pathlib import Path
import csv,json,math
import cadquery as cq
import trimesh
P=Path(__file__).resolve().parent; S=P.parent
def box(x,y,z,a,b,c):
 return cq.Workplane().box(a,b,c).val().translate((x,y,z))
def rod(x,y,z,d,l):
 return cq.Solid.makeCylinder(d/2,l,(x,y,z-l/2),(0,0,1))
def slot(x,y,z,l,w,h):
 return cq.Workplane().slot2D(l,w,0).extrude(h).val().translate((x,y,z-h/2))
def merge(*ss):return ss[0].fuse(*ss[1:]).clean()
def solid_file(name):return cq.importers.importStep(str(S/'step'/f'{name}.step')).val()
cowl=solid_file('Cowl');pcb=solid_file('P01');lcd=solid_file('LCD1')
u12=box(0,10.555,128.45,18,25.5,3.3)
camera=box(0,-28.6,139.55,9,11.4,9)
pcbt=pcb.BoundingBox().zmax
assert abs(pcbt-126.8)<.01,pcbt
with (S.parents[0]/'PCB/核查/P01-焊盘.csv').open('r',encoding='utf-8-sig') as f:
 pads={r['位号.焊盘']:r for r in csv.DictReader(f)}
for ref,target in [('SW2.2',(9.8,-8.75)),('SW3.1',(-15.42507,-1.8))]:
 assert abs(float(pads[ref]['x'])-target[0])<.01 and abs(float(pads[ref]['y'])-target[1])<.01
# SW3 stem nominal y=2.4, z129.3.
# Two-piece button: underside crank enters from interior, screw-on cap inserted from exterior.
talk=merge(rod(-13.2,-4,145.5,5.85,5.9),
 box(-13.2,-.8,141.5,4.2,10.6,3.2),
 rod(-13.2,-4,142.7,5.0,4.3),
 rod(-13.2,2.4,135.3,3.0,11.7),
 rod(-13.2,2.4,129.8,2.0,.5)).cut(rod(-13.2,-4,147.2,1.7,5))
# lower tip ends at z129.55, 0.25 clearance to rated SW3 top. External cap permits .50 mm total.
talkcap=rod(-13.2,-4,149.15,9.0,1.4).cut(rod(-13.2,-4,149.15,2.3,3))
# Privacy guide clamps to existing 19 x 5.3 slot via two end ears.
guide=merge(slot(8,-15,148.85,21,7.7,1.4),slot(8,-15,147.30,18.2,4.7,1.8))
for x in [1.5,15.3]:guide=guide.cut(rod(x,-15,148,2.3,7))
guide=guide.cut(box(9.8,-15,148,5.4,3.4,5))
keepers=[]
for x in [1.5,15.3]:
 keepers.append(box(x,-15,145.55,3.2,7.8,1.4).cut(rod(x,-15,145.55,1.7,3)))
# sliding rectangular stem 3 x3 => external 2.4 mm stroke, adjust stop shims to the exact real switch
fork=merge(box(9.8,-15,146.75,3,3,8.5),box(9.8,-10.4,141.8,4,12.0,3),
 box(9.8,-5.8,138.6,4.3,4.7,6.4),box(9.8,-5.8,134.55,4.6,4.8,2.7))
fork=fork.cut(box(9.8,-5.8,134.7,2.24,2.6,3.1),rod(9.8,-15,149.5,1.7,4.5))
handle=slot(9.8,-15,152.0,9,5.8,2).cut(rod(9.8,-15,152.0,2.3,4))
pieces={'Talk_Pushrod':talk,'Talk_Cap':talkcap,'Privacy_Guide':guide,'Privacy_Keep_A':keepers[0],'Privacy_Keep_B':keepers[1],'Privacy_Fork':fork,'Privacy_Handle':handle}
# PCB body envelopes for switch/mic; no assumed board components beyond these and U12.
sw2body=box(9.8,-5.8,129.15,8.6,6.8,4.7)
sw3body=box(-13.2,2.4,127.75,4.5,3.5,1.9)
mic=box(-20,1.3,127.6,3.5,2.65,1.6)
fixed={'Cowl':cowl,'P01':pcb,'LCD':lcd,'U12':u12,'CAM1':camera,'SW2 body':sw2body,'SW3 body':sw3body,'MIC':mic}
check={}
def test(n,s,others=fixed):
 for key,o in others.items():
  vol=s.intersect(o).Volume()
  check[f'{n}/{key}']={'intersect_mm3':round(vol,6),'distance_mm':round(s.distance(o),5)}
for name,s in pieces.items():test(name,s)
for k in range(6):
 d=k*.1
 test(f'Talk@{d:.1f}',talk.translate((0,0,-d)))
 test(f'TalkCap@{d:.1f}',talkcap.translate((0,0,-d)))
for k in range(-12,13):
 d=k*.1
 f=fork.translate((d,0,0));h=handle.translate((d,0,0))
 test(f'PrivacyFork@{d:.1f}',f,{**fixed,'Guide':guide,'KeepA':keepers[0],'KeepB':keepers[1]})
 test(f'PrivacyHandle@{d:.1f}',h,{**fixed,'Guide':guide})
# record first to retain negative results
(P/'几何验证.json').write_text(json.dumps(check,indent=2,ensure_ascii=False),encoding='utf8')
bad={k:v for k,v in check.items() if v['intersect_mm3']>.01}
print('collisions',bad,flush=True)
assert set(bad)=={'TalkCap@0.5/Cowl'},bad
assert check['TalkCap@0.4/Cowl']['distance_mm']>0
assert all(check[f'PrivacyFork@{v}/Guide']['distance_mm']<1e-4 for v in ['-1.2','1.2'])
for name,s in pieces.items():
 print(name,s.isValid(),len(s.Solids()),s.Volume(),flush=True)
 assert s.isValid() and len(s.Solids())==1
 cq.exporters.export(s,str(P/(name+'.step')))
 s.exportStl(str(P/(name+'.stl')),tolerance=.035,angularTolerance=.10)
 mesh=trimesh.load(P/(name+'.stl'),force='mesh',process=True)
 assert mesh.is_watertight,name
