"""Blender 4.5, Cycles. Render the STEP tessellation, no painted-on hardware."""
from pathlib import Path
import bpy, json, sys, numpy as np, math
from mathutils import Vector,Matrix
from math import radians
F=Path(__file__).resolve().parents[1]; W=F/'.work'; out=F/'views'
m=json.loads((W/('joints.json' if '--joints' in __import__('sys').argv else 'controls.json' if '--controls' in sys.argv else 'model.json')).read_text())
def rgb(s):return tuple((int(s[i:i+2],16)/255)**2.2 for i in (0,2,4))+(1,)
def material(name):
    if name in bpy.data.materials:return bpy.data.materials[name]
    mat=bpy.data.materials.new(name);mat.use_nodes=True
    bs=mat.node_tree.nodes.get('Principled BSDF');clr=rgb(m['palette'][name])
    bs.inputs['Base Color'].default_value=clr
    bs.inputs['Roughness'].default_value={'lens':.08,'iris':.09,'visor':.185,'metal':.26,'shadow':.31,'porcelain':.33,'rubber':.56}.get(name,.39)
    if name in ('visor','iris','lens','porcelain'):
        bs.inputs['Coat Weight'].default_value=.34 if name!='porcelain' else .11
        bs.inputs['Coat Roughness'].default_value=.18
    if name=='metal':bs.inputs['Metallic'].default_value=.85
    if name in ['cyan','peach','spark','lens']:
        bs.inputs['Emission Color'].default_value=clr
        bs.inputs['Emission Strength'].default_value={'cyan':2.2,'peach':1.1,'spark':2.8,'lens':.3}[name]
    return mat
def aim(o,target):o.rotation_euler=(Vector(target)-o.location).to_track_quat('-Z','Y').to_euler()
def area(pt,power,size,color,sy=None):
    b=bpy.data.lights.new('Softbox','AREA');b.energy=power;b.color=color;b.shape='RECTANGLE';b.size=size;b.size_y=sy or size
    o=bpy.data.objects.new('Softbox',b);bpy.context.collection.objects.link(o);o.location=pt;aim(o,(0,0,.75))
views={'hero':((.59,-1.0,.39),4,6,1.83),'front':((0,-1,.001),0,0,1.72),'rear':((-.62,1,.53),0,0,2.03),'tilt':((.55,-1,.28),-29,22,1.89),'under':((-.65,-1,-.19),0,23,1.83),'open':((.68,-1,.50),0,0,1.94),'openrear':((-.6,1,.76),0,0,1.94)}
def draw(view,final):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    s=bpy.context.scene;s.render.engine='CYCLES';s.cycles.samples=14 if final else 5
    s.cycles.max_bounces=5;s.cycles.use_denoising=True;s.cycles.adaptive_threshold=.035
    s.view_settings.view_transform='AgX';s.view_settings.look='AgX - Medium High Contrast';s.view_settings.exposure=-.35
    s.render.resolution_x=s.render.resolution_y=920 if final else 660;s.render.resolution_percentage=100
    s.world=bpy.data.worlds.new('Ambient');s.world.use_nodes=True
    s.world.node_tree.nodes['Background'].inputs[0].default_value=(.73,.87,1,1)
    s.world.node_tree.nodes['Background'].inputs[1].default_value=.52
    vec,yaw,pitch,size=views[view]
    pivot=np.array([0,0,m['h']])
    for n,p in m['parts'].items():
        if view=='open' and (p['role']=='pixel' or n in ('Glass','Dock','RearCover','Cowl','Trim','Aperture','Lens','LensRim','LensGlint','LCD1','FrontBadge')):continue
        if view=='openrear' and (n in ('RearCover','SpeakerMesh','Dock','Vents-1','Vents1','FrontBadge','Accent0','Accent1','Accent2')):continue
        with np.load(W/(n+'.npz')) as z:v=z['v'];t=z['t']
        if p['g']=='head':v=(v-pivot)@np.array(Matrix.Rotation(radians(-pitch),3,'X')).T+pivot
        if p['g']!='base':v=v@np.array(Matrix.Rotation(radians(yaw),3,'Z')).T
        mesh=bpy.data.meshes.new(n);mesh.from_pydata((v*.01).tolist(),[],t.tolist());mesh.update()
        mesh.shade_smooth();mesh.set_sharp_from_angle(angle=radians(28))
        mesh.materials.append(material(p['mat']))
        ob=bpy.data.objects.new(n,mesh);bpy.context.collection.objects.link(ob)
    bpy.ops.mesh.primitive_plane_add(size=200,location=(0,0,-.001))
    m['palette']['surface']='9DB6BD' if view not in ['rear','open'] else 'D1C7BB'
    bpy.context.object.data.materials.append(material('surface'))
    if view in ('front','under'):
        bpy.context.object.hide_render=True
        s.world.node_tree.nodes['Background'].inputs[0].default_value=(.40,.55,.64,1)
    area((-2.1,-2.2,3.9),210,2.9,(1,.88,.74),2.7)
    area((2.1,-.55,1.93),72,1.6,(.66,.84,1),3.4)
    area((-.55,2.14,2.9),168,1.9,(1,.92,.77),1.24)
    area((-1.15,-1.5,.4),12,.61,(1,.93,.82),1.3)
    cam=bpy.data.cameras.new('Camera');o=bpy.data.objects.new('Camera',cam);bpy.context.collection.objects.link(o);s.camera=o
    center=Vector((0,0,.67 if view!='front' else .685));o.location=center+Vector(vec).normalized()*5.8;aim(o,center)
    cam.type='ORTHO';cam.ortho_scale=size
    s.render.filepath=str((out if final else W)/(view+'.png'));bpy.ops.render.render(write_still=True)
for v in sys.argv[1:]:
    if v in views:draw(v,'--final' in sys.argv)

