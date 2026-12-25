"""F / desk companion. Shape study and packaging, in mm. Z up and front -Y."""
from pathlib import Path
import cadquery as cq, json, math, numpy as np, sys
from math import cos,sin,radians
F=Path(__file__).resolve().parents[1]; out=F/'step';work=F/'.work'; project=F.parents[1]
out.mkdir(exist_ok=True); work.mkdir(exist_ok=True)
H=110.0
parts={}; solids={}; doc=cq.Assembly(name="F2_Assembly")
def box(x,y,z,w,d,h,r=0,axis="Z",end=0):
    s=cq.Workplane().box(w,d,h)
    if r:s=s.edges("|"+axis).fillet(r)
    if end:s=s.edges("not |"+axis).fillet(end)
    return s.val().translate((x,y,z))
def rod(x,y,z,d,l,axis="Z"):
    a="XYZ".index(axis);u=[0,0,0];u[a]=1;v=[x,y,z];v[a]-=l/2
    return cq.Solid.makeCylinder(d/2,l,tuple(v),tuple(u))
def add(name,s,color='porcelain',g='head',role='skin'):
    assert s.isValid() and s.Volume()>0,name
    solids[name]=s
    v,t=s.tessellate(.08,.13)
    np.savez(work/(name+'.npz'),v=np.array([x.toTuple() for x in v]),t=np.array(t))
    b=s.BoundingBox()
    parts[name]=dict(mat=color,g=g,role=role,vol=round(s.Volume(),3),bounds=[round(n,3) for n in (b.xmin,b.ymin,b.zmin,b.xmax,b.ymax,b.zmax)])
    doc.add(s,name=name,color=cq.Color('#'+palette[color]))
    return s
palette=dict(porcelain='F5F0E4',shadow='343C43',milk='FDF9EC',visor='091321',iris='152D48',cyan='7DFCF4',peach='FF865E',honey='F49A38',rubber='51565A',board='1D726B',lens='244C77',metal='ADB9B7',black='0B111B',aqua='83E3D3',spark='F6FFFF',teal='458F8F')
def base(n,s,c='porcelain',role='skin'):return add(n,s,c,'base',role)
def inner(n,s,c='board',g='head'):return add(n,s,c,g,'inside')
def pan(n,s,c='shadow'):return add(n,s,c,'pan')
# Two clean continuous shells. A removable hatch stays underneath.
base('Foot',box(0,0,1.43,85,74,2.86,14,'Z',1.12).cut(box(0,-25,1.5,83,24.8,6,4)),'rubber')
base_outer=box(0,0,27.75,96,84,50.5,16.0,'Z',6.6)
body=base_outer.cut(box(0,0,27.75,92.8,80.8,47.3,14.4,'Z',5))
body=body.cut(box(0,0,52,57,57,7,28.4),box(0,-25,3.5,82,24,6,4))
for x,z,w,h in [(18,9.23,12.4,6),(5,9.4,2.6,2.6)]:body=body.cut(box(x,40,z,w,13,h,min(2.6,h/2-.01),'Y'))
body=body.cut(rod(-18,41,16.5,6.2,8,'Y'),box(-21.1,41,16.5,1.5,8,1.15))
for x in [-1,1]:
    slots=[box(47*x,k,34,7,1.9,11-abs(k-9)*.25,.92,'X') for k in range(-5,24,4)]
    body=body.cut(*slots)
    base('Vents'+str(x),box(45*x,9,34,1,34,13,2,'X'),'shadow')
# shallow blind feature, printed metallic inlay
body=body.cut(box(0,-42,30,18,1.7,5,2.45,'Y'))

# The detachable bottom tray carries the PCB and pack. Four underside screws
# join the body bosses, distributing load outside the main PCB.
split=5.15
cut=box(0,0,split-50,130,120,100)
tray=body.intersect(cut)
body=body.cut(box(0,0,split-50+.22,130,120,100))
tray=tray.fuse(box(0,0,4.6,82,65,1.05,5).cut(box(0,-25,4.6,78,22.5,5,2)))
mounts=[(i*42.0,j) for i in (-1,1) for j in (-11,18)]
for x,y in mounts:
    body=body.fuse(rod(x,y,9,6.4,8.2),box(x*1.065,y,9,5.8,6.7,8.1)).cut(rod(x,y,8.5,1.7,7.6))
    tray=tray.fuse(rod(x,y,4.8,6.6,2.0)).cut(rod(x,y,4.55,2.3,5))
for x in (-34.5,34.5):
    for y in (-9.45,34.55):
        tray=tray.fuse(rod(x,y,5.05,5,1.9)).cut(rod(x,y,4.5,1.7,5))
# Battery rails rise from the lower tray with a rear cable opening.
for side in (-1,1):
    y=-25+side*11.9
    tray=tray.fuse(box(0,y,7.3,72,1.2,8.0,0.4))
# Pack door uses own outside-access screws and two captive end stops.
for x in (-40.4,40.4):
    tray=tray.fuse(rod(x,-25,5.1,6.6,5.2)).cut(rod(x,-25,4.2,1.7,8))
base('Dock',body.intersect(base_outer).cut(box(0,0,split-50+.22,130,120,100)).clean())
base('BaseTray',tray.intersect(base_outer).cut(box(0,-25,0,77.2,23.2,35,0.55)).clean())

base('FrontBadge',box(0,-41.7,30,17.6,.98,4.65,2.3,'Y',.25),'shadow')
for i in range(3):base('Accent'+str(i),rod((i-1)*3.85,-42.24,30,1.7,.2,'Y'),'honey' if i==1 else 'metal')
base('SoleReturn',box(0,0,2.7,88,76,1.5,14,'Z',.55).cut(box(0,-25,3.2,88,24,6,4),*[rod(x,y,3,6,8) for x,y in mounts]),'rubber')
base('Hatch',box(0,-25,3.42,87,23.4,1.2,3.8).cut(*[rod(x,-25,3.4,2.3,6) for x in (-40.4,40.4)]),'rubber')

base('IoPlug',box(18,37.5,9.23,9,5,3.3,1.5,'Y').cut(box(18,38,9.23,8,7,2.4,1.15,'Y')),'metal')
base('PlugInsert',box(18,38,9.23,7,3,.7,.33,'Y'),'black')
base('SW1_locknut',rod(-18,42.6,16.5,10,1.6,'Y').cut(rod(-18,42.6,16.5,6.2,3,'Y')),'metal')
base('SW1_bushing',rod(-18,40.5,16.5,5.9,9,'Y'),'metal')
base('SW1_lever',rod(-18,50.1,16.5,3.4,11.7,'Y'),'metal')
inner('SW1_body',box(-18,35.8,16.5,12.8,8.9,11.5,.5,'Y'),'shadow','base')
inner('SW1_terminals',box(-18,29.35,16.5,10,4,8,.25,'Y'),'metal','base')
base('Lightpipe',rod(5,40,9.4,1.8,4.3,'Y'),'honey')
inner('P02',cq.importers.importStep(str(project/'cad/step/P02_outline.step')).val(),'board','base')
inner('J4_XA_mated',box(21.5,-7.25,13.25,10,6.4,11.3,.3),'metal','base')
inner('Pack',box(0,-25,15.9,76,22,22,10.9,'X'),'teal','base')
inner('YawMotor',box(5.3,0,40.5,22.8,12.2,26,1),'shadow','base')

# Removable servo bracket below turntable. Seat clearance is 0.30 mm/side.
yawseat=box(4.9,0,53.8,41.5,24.5,4,4).cut(box(5.3,0,53.8,23.4,12.8,6,.6),*[rod(x,0,53.8,2.3,8) for x in (-8.7,19.3)],box(-13,7,53,9,10,8,1.7))
base('YawSeat',yawseat,'shadow')
# Spline/horn envelope and removable face screws.
inner('YawHorn',rod(0,0,57.2,6,5),'metal','pan')
base('YawBoot',rod(0,0,55,56,8).cut(rod(0,0,55,52.8,12)),'porcelain')
pan('Seam',rod(0,0,59.75,51,1.5).cut(box(-13,6,59.75,9,9,7,1.5)),'black')
pan('PanDrum',rod(0,0,62.99,51,4.54).cut(rod(0,0,62,42,7)),'shadow')
pan('PanAccent',rod(0,0,60.61,51.25,.72).cut(rod(0,0,60.61,49,2)),'honey')
pan('Cap',rod(0,0,65.4,50.9,1.3).cut(box(-2,3.0,65.4,10,10,6,1.5)))
pan('Stem',box(-2,0,87.95,10,9,44,3).cut(box(-2,3.8,87.95,5.6,6.2,46,1.0)))
pan('UnderChin',box(-2,0,75.5,16,12.2,19.0,5.4).cut(box(-2,0,75.5,13,10,24,4)),'rubber')
pan('Shoulder',box(-1,0,67.70,35,19,3.3,9,'Z',1.6).cut(box(-2,0,67.7,17.6,16.6,4,7)),'shadow')
pan('Hub',rod(-2,0,H,13,12.4,'X'))
# Head and bezel. 76 x 64, AA offset 2.65 left with tail towards +X.
head_outer=box(0,1.6,H+3,96,58,70,6.8,'Y',8.1).fuse(box(0,-26.55,H+3,96,16.1,70,6.8,'Y'))
shell=box(0,1.6,H+3,96,58,70,6.8,'Y',8.1).cut(box(0,1.6,H+3,93.2,55.2,67.2,5.4,'Y',7.1))
shell=shell.cut(box(0,-27.5,H+3,102,18,76),box(-2,0,H-32,21.6,55,19.4,3))
# rebuild front lip as separate open ring, clearance pocket behind cover
lip=box(0,-26.55,H+3,96,16.1,70,6.8,'Y').cut(box(0,-26,H+3,93.2,20,67.2,5.4,'Y'))
shell=shell.fuse(lip).clean()
holes=[rod(x,30,H-8+z,1.6,6,'Y') for x in range(-9,10,3) for z in range(-6,7,3) if x*x+z*z<=96]
shell=shell.cut(*holes,rod(-20,-1.8,H+37,1.6,6),box(8,-15,H+37,19,5.3,6,2.6),rod(-13.2,-4,H+37,7.4,6))

# Rear-access shell split. Main front cup maintains display and camera
# position. Rear lid can be unfastened with four M2 screws.
joint_y=14.5
main=shell.intersect(box(0,joint_y-60,H,120,120,120))
rear=shell.intersect(box(0,joint_y+60.25,H,120,120,120))
head_fasteners=[(sx*41.0,H+sz*22.0) for sx in (-1,1) for sz in (-1,1)]
for x,z in head_fasteners:
    # side-connected wall bosses, parallel to removal direction
    extension=box(x*1.085,11.5,z,5.7,9.8,5.5,.7,'Y')
    main=main.fuse(rod(x,11.9,z,5.6,8.8,'Y'),extension).cut(rod(x,13.8,z,1.7,6,'Y'))
    rear=rear.fuse(rod(x,17.0,z,5.6,4.5,'Y'),box(x*1.085,17.0,z,5.7,4.5,5.5,.7,'Y')).cut(rod(x,22.0,z,2.3,20,'Y'),rod(x,24.0,z,4.5,13,'Y'))
# PCB shelves and pilot holes conform to the actual P01 DXF.
for x in (-20.1,20.1):
    for y in (-13.05,22.8):
        shelf=box(x/2+math.copysign(23.25,x),y,123.5,abs(46.5-abs(x))+4.7,4.6,3.0,0.6)
        boss=rod(x,y,123.85,4.6,2.7)
        if y<0:main=main.fuse(shelf,boss).cut(rod(x,y,123.8,1.7,5))
        else:
            back_arm=box(x,17.1,123.5,5.0,15.8,3,.45)
            front_web=box(x/2+math.copysign(23.25,x),11.3,123.5,abs(46.5-abs(x))+4.7,5.2,3,.6)
            main=main.fuse(back_arm,front_web,boss).cut(rod(x,y,123.8,1.7,5))
# The original lens mask stays external. Separate soft display clamps from rear.
for x in (-44.2,44.2):
    for z in (H-20,H+10):
        # Side registration ledges 0.15 nominal gap past glass
        main=main.fuse(box(x*1.055,-31.8,z,1.7,6,7,.5,'Y'))
        main=main.fuse(rod(x*1.015,-23.6,z,3.0,4.0,'Y'),box(x*1.059,-23.6,z,3.5,4.0,6.0,.2,'Y')).cut(rod(x*1.015,-23.6,z,1.7,5,'Y'))
        clamp=box(x*.974,-21.9,z,4.4,1.45,6,.45,'Y').fuse(box(x*1.045,-22.0,z,3.3,4.2,6,.4,'Y'))
        add('LCDClip'+str(x)+'_'+str(z),clamp.cut(rod(x*1.015,-23.6,z,2.3,8,'Y')),'shadow','head','print')
# Internal motor face ring: mounting ear details will follow sample.
tiltSeat=box(7.3,0,H-3.3,2.7,25.4,31.6,3.0,'X').cut(box(7.3,0,H-3.3,8,13.1,27.4,.7,'X'),*[rod(7.3,0,H-5.3+k*13.7,2.3,8,'X') for k in (-1,1)])
# Idler is provisioned on opposite side, axis supported by two saddles.
idlerSeat=box(-24.3,0,H,5.2,17,15.0,2.0,'X').cut(rod(-24.3,0,H,3.25,8,'X'))
for q in (-1,1):
    arm=box(25.8,q*10.2,H-5.3,38.0,3.3,6,.5)
    # Filleted arms attach to side screws in a retained socket below the shell.
    tiltSeat=tiltSeat.fuse(arm).cut(rod(42.8,q*10.2,H-5.3,2.3,9,'X'))
    main=main.fuse(rod(45.7,q*10.2,H-5.3,6.0,3.4,'X')).cut(rod(45.2,q*10.2,H-5.3,1.7,4.7,'X'))
add('TiltSeat',tiltSeat.clean(),'shadow','head','print')
for q in (-1,1):
    idlerSeat=idlerSeat.fuse(box(-34.1,q*5.4,H,22,3.4,6,.45)).cut(rod(-42.1,q*5.4,H,2.3,8,'X'))
    main=main.fuse(rod(-45.5,q*5.4,H,5.2,3.6,'X')).cut(rod(-45.2,q*5.4,H,1.7,4.7,'X'))
add('IdlerSeat',idlerSeat.clean(),'shadow','head','print')
main_service_volume=box(0,joint_y-60,H,120,120,120).fuse(box(0,20.0,123.6,46.0,13,3.5))
screen_clearance=box(0,-28.35,H-2.5,89,11.9,54.3,.4,'Y')
add('Cowl',main.intersect(head_outer).intersect(main_service_volume).cut(screen_clearance).clean())
add('RearCover',rear.intersect(head_outer).clean())

add('SpeakerMesh',box(0,28.75,H-8,22,.6,16,5,'Y'),'shadow')
inner('Speaker1511',box(0,26.4,H-8,15.2,3.7,11.2,1.5,'Y'),'metal')
inner('RearCabinet',box(0,21.4,H-8,18,5.4,14,2,'Y'),'shadow')
add('Talk',rod(-13.2,-4,H+38,6.95,1.5),'honey')
add('Mic',rod(-20,-1.8,H+36.1,2,.6),'shadow')
add('ShutterChannel',box(8,-15,H+37.6,18.8,5.1,.65,2.5),'shadow')
add('PrivacyTab',box(12,-15,H+38.6,10.1,4.6,1.8,2.2,'Z',.6),'honey')
for k in (-1,0,1):add('Ridge'+str(k),box(12+1.75*k,-15,H+39.55,.55,2.9,.4,.25,'Z',.13),'milk')
inner('TiltMotor',box(21.5,0,H-5.3,27,12.2,22.8,1,'X'),'shadow')
inner('TiltSpline',rod(6.2,0,H,6,3.6,'X'),'metal')
inner('Idler',rod(-17,0,H,3,17,'X'),'metal')
inner('P01',cq.importers.importStep(str(project/'cad/step/P01_outline.step')).val().translate((0,0,2.4)),'board')
inner('U12',box(0,10.555,128.45,18,25.5,3.3,.8),'metal')
# Trim pocket and lens chimney. Screen stack entirely behind dark cover.
glass=box(0,-36.25,H+3,95,1.0,69,6.7,'Y',.46).cut(rod(0,-35.5,H+29.55,8.75,6,'Y'))
add('Glass',glass,'visor')
add('Trim',box(0,-35.17,H+3,95,1.10,69,6.7,'Y',.36).cut(box(0,-35,H-2.5,59.0,4,44.6,1.0,'Y'),rod(0,-35,H+29.55,9,4,'Y')),'shadow')
add('LensRim',rod(0,-35.8,H+29.55,8.56,1.72,'Y').cut(rod(0,-35.8,H+29.55,7.55,3,'Y')),'rubber')
add('Lens',rod(0,-35.6,H+29.55,7.45,1.99,'Y'),'iris')
add('Aperture',rod(0,-36.64,H+29.55,4.8,.16,'Y'),'black')
add('LensGlint',rod(-.8,-36.74,H+30.4,1.5,.1,'Y'),'lens')
inner('CAM1',box(0,-28.6,H+29.55,9,11.4,9,1,'Y'),'board')
inner('LCD1',box(0,-28.35,H-2.5,88,10.9,53.3,.4,'Y'),'board')
# Rendered face is drawn on the cover projection, not additional hardware.
def art(n,s,c):add(n,s,c,'head','pixel')
for sign in [-1,1]:
    x=sign*15.3
    art('Eye'+str(sign),box(x,-36.81,H-1.8,11.6,.1,18.8,5.77,'Y'),'cyan')
    for j in range(3):
        art('Blush'+str(sign)+'_'+str(j),box(0,0,0,1.4,.11,3,.66,'Y').rotate((0,0,0),(0,1,0),19).translate((sign*18+(j-1)*2.9,-36.81,H-14.1)),'peach')
arc=rod(0,-36.815,H-5.5,13.4,.11,'Y').cut(rod(0,-36.82,H-5.5,9.4,1,'Y')).intersect(box(0,-36.82,H-14.1,15,1,11))
art('Smile',arc,'cyan')
for i in [-1,1]:art('Dimple'+str(i),rod(i*4.79,-36.815,H-8.6,2,.11,'Y'),'cyan')

# Nominal overlap volume check of critical electronics vs each mechanically
# adjacent structural part. Mating contact at zero volume is allowed.
test_pairs={'P01':['Cowl','RearCover','TiltSeat','IdlerSeat','LCD1'],
            'SW1_body':['Dock','BaseTray','P02','Pack','YawSeat'],
            'SW1_terminals':['Dock','BaseTray','P02','Pack','YawSeat'],
            'P02':['BaseTray','Dock','Hatch','Pack','YawSeat'],
            'LCD1':['Cowl','RearCover','Trim','Glass','CAM1','TiltSeat','IdlerSeat','TiltMotor']+[n for n in solids if n.startswith('LCDClip')],
            'CAM1':['Cowl','RearCover','P01','LCD1'],
            'Pack':['Dock','BaseTray','Hatch','YawSeat','J4_XA_mated'],
            'J4_XA_mated':['Dock','BaseTray','YawMotor','YawSeat','P02'],
            'TiltMotor':['TiltSeat','Cowl','RearCover','P01'],
            'YawMotor':['YawSeat','Dock','P02','Pack']}
mech={}
for a,bs in test_pairs.items():
    for b in bs:
        x,y=solids[a],solids[b]
        vol=x.intersect(y).Volume()
        mech[a+'/'+b]={'overlap_mm3':round(vol,5),'distance_mm':round(x.distance(y),5)}
assert all(len(solids[k].Solids())==1 for k in ('Dock','BaseTray','Hatch','RearCover','Cowl','YawSeat','Stem','Cap','IdlerSeat','TiltSeat'))
print('electromechanical contacts',[(k,v) for k,v in mech.items() if v['overlap_mm3']>.001], flush=True)
assert all(v['overlap_mm3']<.001 for v in mech.values()),mech
assert mech['CAM1/Cowl']['distance_mm']>=1.5,mech['CAM1/Cowl']
(out/'装配实体检查.json').write_text(json.dumps(mech,indent=2),encoding='utf8')
meta=dict(h=H,palette=palette,parts=parts)
(work/'model.json').write_text(json.dumps(meta,indent=2))
doc.export(str(out/'F2-assembly.step'))
read=cq.importers.importStep(str(out/'F2-assembly.step')).val()
print('valid STEP',read.isValid(),len(read.Solids()),'parts',len(parts),'area',57.6*43.2/(96*70),'skin g equivalent',sum(e['vol']*.00126 for e in parts.values() if e['g']=='head' and e['role']=='skin'))




printables=['Dock','BaseTray','Hatch','RearCover','Cowl','YawSeat','Stem','Cap','IdlerSeat','TiltSeat']+[n for n in solids if n.startswith('LCDClip')]
stl=F/'stl';stl.mkdir(exist_ok=True)
for n in printables:
    s=solids[n]
    print(n,'solids',len(s.Solids()),'vol',round(s.Volume(),2),flush=True)
    cq.exporters.export(s,str(out/(n+'.step')))
    s.exportStl(str(stl/(n+'.stl')),tolerance=.12,angularTolerance=.14)
for n in ['P01','P02','LCD1','Pack']:
    cq.exporters.export(solids[n],str(out/(n+'.step')))
