"""Optional Windows x64 project-local IDF bootstrap. No drivers, flash or system installs."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
from urllib.request import urlopen
from zipfile import ZipFile

root = Path(__file__).resolve().parents[1]
cache = root / ".tools"
idf = cache / "esp-idf-v5.5.7"
venv = cache / "venv"
venv_py = venv / "Scripts" / "python.exe"
cache.mkdir(exist_ok=True)


def download(url, file, digest):
    if file.is_file() and (not digest or file_hash(file) == digest):
        return
    print("Fetching", file.name, flush=True)
    part = file.with_suffix(file.suffix + ".part")
    with urlopen(url, timeout=180) as request, part.open("wb") as stream:
        while data := request.read(1024 * 1024):
            stream.write(data)
    if digest and file_hash(part) != digest:
        raise ValueError("SHA256 mismatch: " + file.name)
    os.replace(part, file)


def file_hash(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def run(*command):
    subprocess.run([str(x) for x in command], cwd=root, check=True)


if sys.platform != "win32" or sys.version_info < (3, 11):
    raise SystemExit("Use Windows x64 Python >=3.11 for local setup, or an exported ESP-IDF environment.")
archive = cache / "esp-idf-v5.5.7.zip"
download("https://dl.espressif.com/github_assets/espressif/esp-idf/releases/download/v5.5.7/" + archive.name,
         archive, "78d691644a0033ccf36e4e4e5efd59466afe5a5a91af6435939d72654b2d6709")
if not (idf / "tools" / "idf_tools.py").exists():
    with ZipFile(archive) as z:
        z.extractall(cache)
if not venv_py.is_file():
    run(sys.executable, "-m", "venv", venv)
constraints = cache / "espidf.constraints.v5.5.txt"
download("https://dl.espressif.com/dl/esp-idf/" + constraints.name, constraints, None)
run(venv_py, "-m", "pip", "install", "--disable-pip-version-check", "-i", "https://pypi.org/simple",
    "-c", constraints, "-r", idf / "tools/requirements/requirements.core.txt")
os.environ.update(IDF_PATH=str(idf), IDF_PYTHON_ENV_PATH=str(venv), IDF_TOOLS_PATH=str(cache),
                  IDF_GITHUB_ASSETS="dl.espressif.com/github_assets", IDF_TARGET="esp32s3")
run(venv_py, idf / "tools/idf_tools.py", "install", "xtensa-esp-elf", "esp32ulp-elf",
    "cmake", "ninja", "esp-rom-elfs")

for name, version, digest in (
    ("esp32-camera", "2.1.3", "027b80215a9574202a7d434d7185d883c8ed3f5e71d10615b16d39c716ca1082"),
    ("esp_jpeg", "1.3.2", "a90782a04062b5803275443b6598c4475bca2f215482e8d401ea58c9ff1ede65"),
    ("esp_tinyusb", "2.4.0", "db34584e55305f2248ec3a07b3f15bcc02c63cd1035338de340a635ff31e069e"),
    ("tinyusb", "0.21.0~6", "9a7ab03518fb4ef389e4ad9715242a8ec063a201020624ea488015e27e63c51b"),
):
    asset = f"espressif__{name}-v{version.replace('~', '_')}.zip"
    path = cache / (name + ".zip")
    download(f"https://components-file.espressif.com/components/espressif/{name}/{version}/{asset}",
             path, digest)
    target = cache / "components" / name
    if not (target / "CMakeLists.txt").is_file():
        with ZipFile(path) as z:
            z.extractall(target)
