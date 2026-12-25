from pathlib import Path
import json, io, zipfile, hashlib, trimesh
root=Path(__file__).resolve().parents[1]
dest=root.parent/'生产/F2-打印件.zip'
excluded={'Talk','ShutterChannel','PrivacyTab','Cap','Shoulder','PanDrum','PanAccent'}
msg="""F2 一台份打印 · 单位 mm · 逐件 100% 等比打印，每份一件
14 个主件 + 11 个附件 + 7 个操作件，均为装配坐标，切片逐件落到平台。四件屏夹和左右格栅都要保留。
主壳暖白 PETG，内件和饰条石墨灰，Talk_Cap、Privacy_Handle 可用橙色。YawBoot、UnderChin 用软质 TPU。透明面盖另用 1 mm PC 加工。
先试打屏夹、舵机座、叉和压杆。建议首件 0.16 mm 层高、3 道壁，按切片预览调整方向与支撑。精细操作件视设备改用细喷嘴或尼龙打印。去除所有孔内支撑和毛刺。不要让螺尖触碰电池。
装配参考 F2-生产总装.step。不要加打旧的 Talk、ShutterChannel、PrivacyTab。
"""
with zipfile.ZipFile(dest,'w',zipfile.ZIP_DEFLATED,compresslevel=7)as out:
 out.writestr('打印与安装.txt',(msg+'\n'+(root/'承力件/README.md').read_text(encoding='utf-8-sig')+'\n'+(root/'操作件/README.md').read_text(encoding='utf-8-sig')).encode('utf-8-sig'))
 for p in sorted((root/'stl').glob('*.stl')):
  if p.stem not in excluded:out.write((root/'承力件'/p.name)if(root/'承力件'/p.name).exists()else p,('主件/'if(root/'step'/(p.stem+'.step')).exists() else '附件/')+p.name)
 out.write(root/'承力件/IdlerSpacer.stl','主件/IdlerSpacer.stl')
 for p in sorted((root/'操作件').glob('*.stl')):out.write(p,'操作件/'+p.name)
report={}
with zipfile.ZipFile(dest)as z:
 assert z.testzip()is None
 for key in z.namelist():
  if not key.endswith('.stl'):continue
  raw=z.read(key)
  m=trimesh.load(io.BytesIO(raw),file_type='stl',force='mesh')
  assert m.is_watertight and m.is_winding_consistent and m.volume>0,(key,m.is_watertight,m.is_winding_consistent,m.volume)
  report[key]=dict(closed=True,winding=True,volume_mm3=round(m.volume,3),size_mm=m.extents.round(3).tolist(),sha256=hashlib.sha256(raw).hexdigest())
for k,n in [('主件',14),('附件',11),('操作件',7)]:assert sum(p.startswith(k+'/')for p in report)==n
assert len(set(Path(p).stem for p in report))==32
(root/'step/打印包回读.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf8')
print('STL PASS',len(report),dest.stat().st_size)
