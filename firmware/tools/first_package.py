"""Bundle only the lock-checked main build. Inspect staged bytes again after zipping."""
from pathlib import Path
import hashlib, subprocess, sys, zipfile, json, tempfile, os
from profiles import profile, verify
from check_image import check

root=Path(__file__).resolve().parents[1]
build=root/'build'
check(build)
verify(build,profile('first',{}))
subprocess.run([sys.executable,'-B',str(root/'tests/first_board.py'),str(build)],check=True)
targets=['flash_args','bootloader/bootloader.bin','RobotDevice.bin','partition_table/partition-table.bin',
         'ota_data_initial.bin','assets.bin']
data={n:(build/n).read_bytes() for n in targets}
layout=json.loads((build/'flasher_args.json').read_text())['flash_files']
actual=[line.split() for line in data['flash_args'].decode().splitlines()[1:]]
if {int(o,0):n for o,n in actual}!={int(o,0):n for o,n in layout.items()} or set(layout.values())!=set(targets[1:]):
    raise SystemExit('flash manifest mismatch')
version=data['RobotDevice.bin'][48:80].split(b'\0')[0].decode('ascii')
if version!='0.2.3':raise SystemExit('unexpected version')
data['README.txt']=f"""RobotDevice {version} · P01R2 + P02R2 · ESP32-S3 N8R2
配套 RobotHost 1.5.0，仅供分段上电复核后的空白首板。背光 0%，相机与舵机关闭。
先查工程 procurement/R2-来料与首板检查.md。电脑连接时 J8 必须开路，电池、舵机、未核准的屏和相机断开。
flash_args 给出五个文件的相对路径与偏移。RobotDevice.bin 仅为应用分区。
本包含 OTA 初始状态，不用于保留已部署配置或原有回退状态的设备，不含个人数据或无线凭据。
背光锁定时无法核对配对短码。须先验证实屏引脚、电气条件和有效极性，单独构建 screen 阶段。
原生下载通道安装确认后的亮屏版本，退出配对且未连接时长按机身键自测。只有看清两端相同短码才能确认。
未进行实物验收，不包含任何相机或动作解锁版。
""".encode('utf-8-sig')
digest=lambda b: hashlib.sha256(b).hexdigest()
data['SHA256SUMS']=''.join(f'{digest(b)}  {k}\n' for k,b in data.items()).encode()
dest=build/f'RobotDevice-{version}-R2-FirstBoard.zip'
with tempfile.TemporaryDirectory(dir=build) as d:
    tmp=Path(d)/dest.name
    with zipfile.ZipFile(tmp,'w',zipfile.ZIP_DEFLATED) as z:
        for n,b in data.items():
            item=zipfile.ZipInfo(n,(2026,12,27,0,0,0))
            z.writestr(item,b,compress_type=zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(tmp) as z:
        if z.testzip() or z.namelist()!=list(data) or any(z.read(k)!=v for k,v in data.items()):
            raise SystemExit('archive mismatch')
    os.replace(tmp,dest)
print(dest,digest(dest.read_bytes()))
