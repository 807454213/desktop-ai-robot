"""Run a synthetic CDC phrase on an isolated Xtensa CPU, writing the real ISR's LEDC fields to RAM.

Requires the Windows ESP-IDF 5.5.7 Ninja build and usb_pair_handoff fixture.
The release ELF, boot safety state and pin drivers are never modified.
"""
from pathlib import Path
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.environ["IDF_PATH"] + "/tools")
from idf_py_actions.qemu_ext import QEMU_TARGETS  # noqa: E402

root = Path(__file__).resolve().parents[1]
build = root / "build"
test = root / "tests/pwm_replay.cpp"
raw = (root / "build-native/synthetic-cdc.play").read_bytes()
tool = shutil.which("xtensa-esp32s3-elf-g++.exe")
qemu = next((Path(os.environ["IDF_TOOLS_PATH"]) / "tools").glob(
    "qemu-xtensa/*/qemu/bin/qemu-system-xtensa.exe"))
hidden = getattr(subprocess, "CREATE_NO_WINDOW", 0)


def expected():
    count = len(raw) // 644
    if not 4 < count <= 1500 or len(raw) % 644:
        raise ValueError("Malformed synthetic PLAY capture")
    active, lo, hi, checksum = 0, 128, 128, 2166136261
    for k in range(count):
        stream, tag, *samples = struct.unpack_from("<HH320h", raw, k * 644)
        if stream != 1 or tag != k + (32768 if k == count - 1 else 0):
            raise ValueError(f"Bad synthetic stream or block at {k}")
        for sample in samples:
            code = 128 + int(sample * 114 / 32768)
            active += int(code != 128)
            lo, hi = min(lo, code), max(hi, code)
            checksum = ((checksum ^ code) * 16777619) & 0xffffffff
    return (f"PWM_REPLAY_PASS blocks={count} samples={count*320} active={active} "
            f"min={lo} max={hi} checksum={checksum:08x}")


def run(args):
    # Keep the Windows linker independent of inherited console and pipe handles.
    with tempfile.TemporaryFile(dir=build) as log:
        proc = subprocess.run(args, cwd=build, stdout=log, stderr=subprocess.STDOUT,
                              timeout=90, creationflags=hidden)
        if proc.returncode:
            log.seek(0)
            detail = log.read().decode(errors="replace")[-1200:]
            raise RuntimeError(f"{args[0]} exit {proc.returncode}: {detail}")


def build_test(tmp):
    # Compile the real callback against a RAM target. Reuse the production playback
    # object, SDK archives, linker script, ABI and flags, but omit libmain.a entirely.
    (tmp / "clip.inc").write_text("\n".join(
        ",".join(map(str, raw[k:k+32])) + "," for k in range(0, len(raw), 32)), encoding="ascii")
    db = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    cmd = next(x["command"] for x in db if Path(x["file"]).resolve() == root / "main/board/io.cpp")
    args = re.split(r'g\+\+\.exe"? ', cmd, maxsplit=1)[-1].rsplit(" -o ", 1)[0]
    if not tool or args == cmd or "g++.exe" in args or re.search(r" -o | -M[DTF] ", args):
        raise RuntimeError("Review changed IDF compiler command before replay")
    obj = tmp / "replay.obj"
    rsp = tmp / "test.rsp"
    rsp.write_text(f'{args} -I"{tmp.as_posix()}" -o "{obj.as_posix()}" -c "{test.as_posix()}"',
                   encoding="utf-8")
    run([tool, "@" + str(rsp)])
    lines = (build / "build.ninja").read_text(encoding="utf-8").splitlines()
    i = next(i for i, line in enumerate(lines) if line.startswith("build RobotDevice.elf:"))
    cfg = dict(row.strip().split(" = ", 1) for row in lines[i+1:i+13]
               if row.startswith("  ") and " = " in row)
    flags = cfg["LINK_FLAGS"].replace((build / "RobotDevice.map").as_posix(),
                                      (tmp / "test.map").as_posix())
    libs = cfg["LINK_LIBRARIES"]
    if ("RobotDevice.map" in flags or tmp.as_posix() not in flags or
            libs.count("esp-idf/main/libmain.a") != 1):
        raise RuntimeError("Review changed IDF linker command before replay")
    elf = tmp / "test.elf"
    objects = ['CMakeFiles/RobotDevice.elf.dir/project_elf_src_esp32s3.c.obj', f'"{obj.as_posix()}"']
    objects.extend(f"esp-idf/main/CMakeFiles/__idf_main.dir/core/{n}.cpp.obj"
                   for n in ("playback", "wire"))
    rsp.write_text("\n".join((cfg["FLAGS"], flags, " ".join(objects), cfg["LINK_PATH"],
                              libs.replace("esp-idf/main/libmain.a", ""), f'-o "{elf.as_posix()}"')),
                   encoding="utf-8")
    run([tool, "@" + str(rsp)])
    app = tmp / "test.bin"
    run([sys.executable, "-m", "esptool", "--chip", "esp32s3", "elf2image",
         "--flash_mode", "dio", "--flash_freq", "80m", "--flash_size", "8MB",
         "--elf-sha256-offset", "0xb0", "--min-rev-full", "0", "--max-rev-full", "99",
         "-o", app, elf])
    return app.read_bytes()


def replay(tmp, app):
    flash = bytearray(b"\xff" * 0x800000)
    meta = json.loads((build / "flasher_args.json").read_text(encoding="utf-8"))
    if meta["flash_files"].get("0x10000") != "RobotDevice.bin":
        raise RuntimeError("Unexpected IDF partition offset")
    for off, name in meta["flash_files"].items():
        start = int(off, 0)
        blob = app if start == 0x10000 else (build / name).read_bytes()
        flash[start:start + len(blob)] = blob
    (tmp / "flash.bin").write_bytes(flash)
    efuse = bytearray(QEMU_TARGETS["esp32s3"].default_efuse)
    efuse[24 + 24 + 128 // 8] = 1  # virtual calibration-format field, as in qemu_boot.py
    (tmp / "virtual-efuse.bin").write_bytes(efuse)
    cmd = [qemu, "-M", "esp32s3", "-m", "2M", "-drive", "file=flash.bin,if=mtd,format=raw",
           "-drive", "file=virtual-efuse.bin,if=none,format=raw,id=efuse",
           "-global", "driver=nvram.esp32s3.efuse,property=drive,value=efuse",
           "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true",
           "-no-reboot", "-nic", "none", "-nographic", "-monitor", "none", "-serial", "file:serial.log"]
    uart = tmp / "serial.log"
    uart.touch()
    machine = subprocess.Popen(cmd, cwd=tmp, creationflags=hidden)
    try:
        end = time.monotonic() + 30
        while machine.poll() is None and time.monotonic() < end:
            messages = uart.read_text(errors="replace")
            if "PWM_REPLAY_" in messages and messages.endswith("\n"):
                break
            time.sleep(0.10)
    finally:
        if machine.poll() is None:
            machine.terminate()
        machine.wait(timeout=10)
    return uart.read_text(errors="replace")


if __name__ == "__main__":
    result = expected()
    files = [build / ("RobotDevice." + ext) for ext in ("bin", "elf", "map")]
    before = [hashlib.sha256(path.read_bytes()).digest() for path in files]
    with tempfile.TemporaryDirectory(prefix="pwm-", dir=build) as folder:
        trace = replay(Path(folder), build_test(Path(folder)))
    if before != [hashlib.sha256(path.read_bytes()).digest() for path in files]:
        raise RuntimeError("Unexpected release artifact change")
    if result not in trace.splitlines() or "PWM_REPLAY_FAIL" in trace:
        raise RuntimeError(f"Expected {result}, got {trace[-700:]}")
    print("Synthetic CDC PLAY SHA256=" + hashlib.sha256(raw).hexdigest())
    print("Virtual Xtensa, LEDC register image in RAM, manually clocked: " + result)
