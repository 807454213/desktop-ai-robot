"""Run the unmodified ESP32-S3 image in a disposable, network-isolated Espressif QEMU."""
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import zlib
import psutil

sys.path.insert(0, os.environ["IDF_PATH"] + "/tools")
from idf_py_actions.qemu_ext import QEMU_TARGETS  # noqa: E402

root = Path(__file__).resolve().parents[1]
build = (root / (sys.argv[1] if len(sys.argv) > 1 else "build")).resolve()
tools = Path(os.environ["IDF_TOOLS_PATH"]) / "tools"
for pattern in ("qemu-xtensa/*/qemu/bin", "xtensa-esp-elf-gdb/*/xtensa-esp-elf-gdb/bin"):
    path = next(tools.glob(pattern), None)
    if path:
        os.environ["PATH"] = str(path) + os.pathsep + os.environ["PATH"]
os.environ["PATH"] += os.pathsep + sys.base_prefix
qemu = shutil.which("qemu-system-xtensa")
gdb = shutil.which("xtensa-esp32s3-elf-gdb")
if not qemu or not gdb:
    raise SystemExit("Install qemu-xtensa and xtensa-esp-elf-gdb with IDF Tools.")

tasks = ["app_main", "device::board::actuate", "device::board::monitor",
         "device::board::panel", "device::board::communications", "device::board::microphone"]
if json.loads((build / "config/sdkconfig.json").read_text(encoding="utf-8"))["ROBOT_CAM_COMPATIBLE"]:
    tasks.append("device::board::imaging")


def run(vm_dir, boot, profile=None):
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    cmd = [qemu, "-M", "esp32s3", "-m", "2M",
           "-drive", "file=flash.bin,if=mtd,format=raw",
           "-drive", "file=virtual-efuse.bin,if=none,format=raw,id=efuse",
           "-global", "driver=nvram.esp32s3.efuse,property=drive,value=efuse",
           "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true",
           "-no-reboot", "-nic", "none", "-nographic", "-monitor", "none",
           "-serial", "file:serial.log", "-S", "-gdb", f"tcp:127.0.0.1:{port}"]
    commands = ["set confirm off", "set pagination off", "set remotetimeout 8",
                f"target remote 127.0.0.1:{port}", "break panic_abort"]
    if profile is None:
        commands.extend("tbreak " + task for task in tasks)
        commands.extend(["continue"] * len(tasks))
        commands += ["break device::Control::tick", f"ignore {len(tasks)+2} 120", "continue",
                     "p 'device::board::rt'.safety_up._M_base._M_i",
                     "p 'device::board::rt'.lockout._M_base._M_i",
                     "p 'device::board::rt'.node.state.low_",
                     "p 'device::board::rt'.node.state.motion_.mv_",
                     "p 'device::board::rt'.node.state.motion_.stage_",
                     "p 'device::board::rt'.node.state.sound_available_",
                     "p 'device::board::rt'.node.state.sound_.play_"]
    else:
        # Stop before Wi-Fi initialization. The caller's stack slot is stable after the
        # Xtensa register window has rotated back. No real credentials are ever loaded.
        commands += ["tbreak device::board::wifi_profile", "continue", "finish",
                     "set $item = &entry", "dump binary memory fixture.bin $item ($item+1)"]
    commands.append("detach")
    (vm_dir / "probe.gdb").write_text("\n".join(commands) + "\n", encoding="ascii")
    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    path = build / f"qemu-boot-{boot}.log"
    with (vm_dir / "qemu.log").open("wb") as qlog, path.open("wb") as log:
        machine = subprocess.Popen(cmd, cwd=vm_dir, stdout=qlog, stderr=qlog, creationflags=flags)
        try:
            dbg = subprocess.Popen([gdb, "-nx", "-batch", str(build / "RobotDevice.elf"),
                                    "-x", "probe.gdb"], cwd=vm_dir, stdout=log, stderr=log,
                                   creationflags=flags)
            try:
                status = dbg.wait(timeout=75)
            except subprocess.TimeoutExpired:
                for child in psutil.Process(dbg.pid).children(recursive=True):
                    child.kill()
                dbg.kill()
                dbg.wait(timeout=5)
                raise
        finally:
            if machine.poll() is None:
                machine.terminate()
            machine.wait(timeout=10)
    trace = path.read_text(errors="replace")
    if profile is not None:
        fixture = vm_dir / "fixture.bin"
        if (status or "hit Breakpoint 1, panic_abort" in trace or not fixture.is_file() or
                "Value returned is $1 = true" not in trace or fixture.read_bytes() != profile):
            raise RuntimeError(f"Virtual Wi-Fi profile readback failed, see {path}")
        print("Virtual provisioning: firmware decoded an encrypted UTF-8 network profile, no radio")
        return
    for task in tasks:
        if not re.search(r"hit Temporary breakpoint \d+, " + re.escape(task) + r" \(", trace):
            raise RuntimeError(f"{task} not reached, see {path}")
    outputs = re.findall(r"^\$\d+ = (.+)$", trace, re.M)
    if (status or "hit Breakpoint 1, panic_abort" in trace or
            outputs != ["true", "true", "true", "0", "device::Motion::Phase::Off", "true", "false"]):
        raise RuntimeError(f"Safety state mismatch on virtual board, see {path}")
    contents = (vm_dir / "flash.bin").read_bytes()
    keys = contents[0xf000:0xf044]
    cfg = contents[0x7d0000:]
    if (zlib.crc32(keys[:64], 0xffffffff) != int.from_bytes(keys[64:], "little") or
            cfg == b"\xff"*0x30000):
        raise RuntimeError("Virtual device did not initialize NVS")
    print(f"Virtual boot {boot}: app_main and {len(tasks)-1} tasks, 121 control ticks, ADC unavailable, drives locked, audio initialized/idle")
    return keys, cfg


with tempfile.TemporaryDirectory(prefix="s3-", dir=build) as temp:
    directory = Path(temp)
    metadata = json.loads((build / "flasher_args.json").read_text(encoding="utf-8"))
    flash = bytearray(b"\xff" * 0x800000)
    for offset, name in metadata["flash_files"].items():
        start = int(offset, 0)
        blob = (build / name).read_bytes()
        flash[start:start+len(blob)] = blob
    (directory / "flash.bin").write_bytes(flash)
    # IDF's S3 constructor spins in ADC self-calibration on QEMU's empty factory data.
    # Only the emulated BLK2 calibration-format field (bit 128) is supplied. No ADC reading,
    # firmware patch, access to a real device or alteration of the board's eFuses.
    simulated = bytearray(QEMU_TARGETS["esp32s3"].default_efuse)
    simulated[24+24+128//8] = 1
    (directory / "virtual-efuse.bin").write_bytes(simulated)
    first = run(directory, 1)
    second = run(directory, 2)
    if first != second:
        raise RuntimeError("Virtual key/config persistence mismatch")
    print("NVS keys and configuration survived restart without reprovisioning")

    # Use a different factory-blank virtual flash. Never load real secrets from .local.
    sys.path.insert(0, str(root / "tools"))
    from wifi import make_images
    ssid, password = "机器人-" + "Z"*22, "demo-only-" + "P"*53
    keys, profiles = make_images([(ssid, password), ("office-test", "other-demo")])
    if any(s.encode() in profiles for s in (ssid, password, "office-test", "other-demo")):
        raise RuntimeError("Cleartext network data in an encrypted fixture")
    flash[0xf000:0x10000] = keys
    flash[0x7d0000:] = profiles
    (directory / "flash.bin").write_bytes(flash)
    expected = ssid.encode().ljust(33, b"\0") + password.encode().ljust(65, b"\0")
    run(directory, "wifi", expected)
    keys, profiles = make_images([(ssid, password), ("office-test", "other-demo")], packed=True)
    if any(s.encode() in profiles for s in (ssid, password, "office-test", "other-demo")):
        raise RuntimeError("Cleartext network data in USB-format NVS")
    flash[0xf000:0x10000] = keys
    flash[0x7d0000:] = profiles
    (directory / "flash.bin").write_bytes(flash)
    run(directory, "wifi-usb", expected)


    # Reuse only the locked release binary in both virtual slots. Interrupt the second
    # slot before the health check succeeds. A new boot must retire it and start A.
    if '--rollback' in sys.argv:
        import struct
        flags = json.loads((build/'config/sdkconfig.json').read_text(encoding='utf-8'))
        if not flags['BOOTLOADER_APP_ROLLBACK_ENABLE']:
            raise RuntimeError('OTA rollback disabled')
        app = (build/'RobotDevice.bin').read_bytes()
        assert flash[0x10000:0x10000+len(app)] == app and len(app)<0x300000
        flash[0x310000:0x310000+len(app)] = app
        for address,seq,state in ((0xd000,1,2),(0xe000,2,0)):
            crc = zlib.crc32(struct.pack('<I',seq),0xffffffff)
            struct.pack_into('<I20sII',flash,address,seq,b'\xff'*20,state,crc)
        backing = directory/'flash.bin'
        backing.write_bytes(flash)
        for label,state in [('trial',1),('fallback',4)]:
            run(directory,label)
            image=backing.read_bytes()
            observed=[struct.unpack_from('<I',image,off+24)[0] for off in (0xd000,0xe000)]
            if observed != [2,state]:
                raise RuntimeError(f'Unexpected OTA journal after {label}: {observed}')
        print('Virtual OTA interrupt: A valid, B new -> pending verify -> aborted, A booted locked')
