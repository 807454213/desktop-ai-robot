"""Check factory defaults and the effective IDF configuration before first power-up."""
import json
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
expected = {"ROBOT_BACKLIGHT_PERCENT": 0, "ROBOT_CAM_COMPATIBLE": False,
            "ROBOT_PATH_MOHM": 0, "ROBOT_SETTLE_MS": 0}
errors = []


def check(label, config):
    for key, want in expected.items():
        got = config.get(key)
        if type(got) is not type(want) or got != want:
            errors.append(f"{label}: {key}={got!r}, expected {want!r}")


def value(v):
    return {"y": True, "n": False}.get(v, int(v) if v.isdecimal() else v)


defaults = {}
kconfig = (root / "main/Kconfig.projbuild").read_text(encoding="utf-8")
for block in re.split(r"(?m)^\s*config\s+", kconfig)[1:]:
    key = block.split()[0]
    if key in expected:
        choices = re.findall(r"(?m)^\s*default\s+(\S+)", block)
        if len(choices) == 1:
            defaults[key] = value(choices[0])
check("Kconfig", defaults)
for filename in ("sdkconfig.defaults", "sdkconfig"):
    config = defaults.copy() if filename.endswith(".defaults") else {}
    for line in (root / filename).read_text(encoding="utf-8").splitlines():
        m = re.fullmatch(r"(?:# )?CONFIG_(ROBOT_\w+)(?:=(\S+)| is not set)", line)
        if m:
            config[m[1]] = value(m[2] or "n")
    check(filename, config)
build = root / (sys.argv[1] if len(sys.argv) > 1 else "build")
check("IDF", json.loads((build / "config/sdkconfig.json").read_text(encoding="utf-8")))
if errors:
    raise SystemExit("First-board locks failed:\n" + "\n".join(errors))
print("First-board locks OK: BL=0, camera disabled, path=0, settle=0.")
