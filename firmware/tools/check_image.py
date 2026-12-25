"""Inspect IDF output only. Does not access a device."""
from pathlib import Path
import hashlib
import json
import struct
import sys
import zlib

layout = {
    "nvs": (1, 2, 0x9000, 0x4000, 0),
    "otadata": (1, 0, 0xd000, 0x2000, 0),
    "nvs_keys": (1, 4, 0xf000, 0x1000, 1),
    "ota_0": (0, 0x10, 0x10000, 0x300000, 0),
    "ota_1": (0, 0x11, 0x310000, 0x300000, 0),
    "assets": (1, 0x40, 0x610000, 0x1c0000, 0),
    "cfg": (1, 2, 0x7d0000, 0x30000, 0),
}


def require(condition, msg):
    if not condition:
        raise SystemExit("Image check failed: " + msg)


def check(build):
    meta = json.loads((build / "flasher_args.json").read_text(encoding="utf-8"))
    settings = json.loads((build / "config/sdkconfig.json").read_text(encoding="utf-8"))
    require(settings["IDF_TARGET"] == "esp32s3" and meta["flash_settings"]["flash_size"] == "8MB",
            "wrong module")
    for option in ("SPIRAM_MODE_QUAD", "ESP_CONSOLE_NONE", "ESP_CONSOLE_SECONDARY_NONE",
                   "BOOTLOADER_APP_ROLLBACK_ENABLE", "SCCB_HARDWARE_I2C_PORT1",
                   "SCCB_HARDWARE_I2C_DRIVER_NEW", "TINYUSB_CDC_ENABLED",
                   "MBEDTLS_SSL_KEYING_MATERIAL_EXPORT", "MBEDTLS_HAVE_TIME_DATE"):
        require(settings.get(option), option)
    flash = {int(k, 0): (build / path).read_bytes() for k, path in meta["flash_files"].items()}
    limits = {0: 0x8000, 0x8000: 0x1000, 0xd000: 0x2000, 0x10000: 0x300000, 0x610000: 0x1c0000}
    require(flash.keys() == limits.keys(), "unexpected flash targets or absent assets")
    for off, data in flash.items():
        require(0 < len(data) <= limits[off], f"slot overflow at 0x{off:x}")
    for off in (0, 0x10000):
        data = flash[off]
        require(data[0] == 0xe9 and data[12:14] == b"\x09\x00", "ESP32-S3 image header")
        require(data[23] == 1 and hashlib.sha256(data[:-32]).digest() == data[-32:], "image digest")
    binary = flash[0x8000]
    table = {}
    for pos in range(0, len(binary), 32):
        magic, kind, sub, start, size, name, flags = struct.unpack_from("<HBBII16sI", binary, pos)
        if magic == 0xebeb:
            require(hashlib.md5(binary[:pos]).digest() == binary[pos+16:pos+32], "partition checksum")
            break
        require(magic == 0x50aa, "partition header")
        name = name.rstrip(b"\0").decode("ascii")
        require(name not in table, "duplicate partition name")
        table[name] = (kind, sub, start, size, flags)
    else:
        require(False, "missing partition checksum")
    require(table == layout, "binary partition map does not match the board")
    font = flash[0x610000]
    signature, version, count, crc = struct.unpack_from("<4sIII", font)
    require(signature == b"RF16" and version == 1 and count == 28239*32 and
            crc == zlib.crc32(font[16:16+count]), "glyph table or CRC")
    app = flash[0x10000]
    print(f"ESP32-S3 OK. boot={len(flash[0])}, app={len(app)}/{limits[0x10000]}, "
          f"assets={len(font)}/{limits[0x610000]}, 7 partitions. SHA256={hashlib.sha256(app).hexdigest()}")
    print("Servo path mOhm / settle ms / BL percent / camera:",
          *(settings[k] for k in ("ROBOT_PATH_MOHM", "ROBOT_SETTLE_MS",
                                  "ROBOT_BACKLIGHT_PERCENT", "ROBOT_CAM_COMPATIBLE")))


if __name__ == "__main__":
    check(Path(sys.argv[1] if len(sys.argv) > 1 else "build"))
