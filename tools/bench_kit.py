"""Build a portable offline workbench. No firmware, orders, local state or credentials."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

root = Path(__file__).resolve().parents[1]
target = root / 'host/.build/R2-9P-离线装配包.zip'


def main():
    for check in (['check_r2_bom.py'], ['assembly_data.py', '--check']):
        subprocess.run([sys.executable,'-B',root/'tools'/check[0],*check[1:]],check=True,cwd=root)
    files = {}
    for name in ['assembly.html','assembly.css','assembly.js','boards.js','viewer.js','model.js']:
        files[name] = (root/'host/src/web'/name).read_bytes()
    for name in [
        'docs/R2-首台工位手册.pdf','pcb/核查/R2/P01R2-EDA.pdf','pcb/核查/R2/P02R2-EDA.pdf',
        'procurement/R2-单台实装BOM.csv','mechanical/面盖加工/F2-面盖手切-A4.pdf',
        'mechanical/9P-fit/9P-cover.pdf','mechanical/9P-fit/9P-gauge.stl',
        'mechanical/9P-fit/Stem-route.stl','mechanical/9P-fit/dimensions.example.json',
        'mechanical/src/dimensions.py','mechanical/装配参考/五金与用料.csv',
    ]:
        files[name] = (root/name).read_bytes()
    files['先读我.txt'] = """R2 双板 / 9P · 首台装配台
完整解压，先看 docs 中的七页手册，使用本机 Edge 打开 assembly.html。
装配记录仅在当前浏览器本地暂存。收工请导出 JSON，换电脑或更新包后可再导入。
三维预览需要 WebGL 2。手焊方向请同时核对 pcb/核查/R2 中的装配图和实际来料。
mechanical/9P-fit 只有量规、可选走线试件及镜头遮片纸样。原 32 件结构包另存于项目。
尺寸脚本可选，使用 python -B mechanical/src/dimensions.py --test，实测后另存模板再传入路径。
这是装配辅助包，使用前按原项目核对供电与验收要求。没有可执行的设备控制命令。
U7 两档先测，U1 留空。连接电脑时 J8 开路。真电池、舵机、未核准的屏及相机先不接。
""".encode('utf-8-sig')
    files['SHA256SUMS'] = ''.join(
        f'{hashlib.sha256(body).hexdigest()}  {name}\n' for name,body in files.items()
    ).encode()
    target.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as tmp:
        archive = Path(tmp)/target.name
        with zipfile.ZipFile(archive,'w') as bundle:
            for name,body in files.items():
                info = zipfile.ZipInfo(name,(2026,12,27,0,0,0))
                bundle.writestr(info,body,compress_type=zipfile.ZIP_DEFLATED)
        with zipfile.ZipFile(archive) as bundle:
            if bundle.testzip() or bundle.namelist()!=list(files) or any(bundle.read(n)!=v for n,v in files.items()):
                raise RuntimeError('offline kit verification failed')
        os.replace(archive,target)
    print(target,len(files),hashlib.sha256(target.read_bytes()).hexdigest())


if __name__=='__main__':
    main()
