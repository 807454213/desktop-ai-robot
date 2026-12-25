"""Build the read-only 16px glyph partition, with its embedded font license."""
import gzip
import hashlib
import pathlib
import struct
import sys
import urllib.request
import zlib

cache = pathlib.Path(__file__).resolve().parents[1] / ".tools"
cache.mkdir(exist_ok=True)


def fetch(file, url, checksum):
    path = cache / file
    data = path.read_bytes() if path.exists() else None
    if data is None or hashlib.sha256(data).hexdigest() != checksum:
        with urllib.request.urlopen(url, timeout=120) as stream:
            data = stream.read()
        if hashlib.sha256(data).hexdigest() != checksum:
            raise ValueError("unexpected font source digest for " + file)
        path.write_bytes(data)
    return data


hexdata = fetch("unifont.hex.gz",
                "https://unifoundry.com/pub/unifont/unifont-16.0.04/font-builds/unifont-16.0.04.hex.gz",
                "f9c8c7802453f47be02677176aeac2342ee96d354fad7a26cedcce48e68e1d9f")
license_text = fetch("unifont.ofl", "https://unifoundry.com/OFL-1.1.txt",
                     "869692af094c57fb7258c57fe26820c759319603321d0ffeb278de3651763ded")
ranges = [(0x20, 0x7f), (0x3000, 0x3100), (0x3400, 0xa000), (0xff00, 0xfff0)]
glyphs = {}
for line in gzip.decompress(hexdata).decode("ascii").splitlines():
    code, raw = line.split(":")
    glyph = bytes.fromhex(raw)
    if len(glyph) == 16:
        glyph = b"".join(bytes((x, 0)) for x in glyph)
    if len(glyph) == 32:
        glyphs[int(code, 16)] = glyph
table = b"".join(glyphs.get(c, glyphs[63]) for a, b in ranges for c in range(a, b))
credits = (b"RobotDevice 16px subset, derived from GNU Unifont 16.0.04.\n"
           b"Copyright (c) Roman Czyborra, Paul Hardy and the Unifont contributors.\n"
           b"Font data distributed under the SIL Open Font License 1.1.\n"
           b"https://unifoundry.com/unifont/\n\n") + license_text
image = struct.pack("<4sIII", b"RF16", 1, len(table), zlib.crc32(table)) + table + credits
if len(image) > 0x1C0000:
    raise ValueError("font exceeds assets partition")
pathlib.Path(sys.argv[1]).write_bytes(image)
print(f"{len(table)//32} glyph slots, {len(image)} bytes, CRC32 {zlib.crc32(table):08x}")
