"""Prepare two private IDF NVS images for a factory-blank device. Never opens a port."""
from esp_idf_nvs_partition_gen.nvs_partition_gen import NVS, Page, check_size
from getpass import getpass
from io import BytesIO
from pathlib import Path
import argparse
import os
import secrets
import struct
import zlib


def make_images(profiles, *, packed=False):
    profiles = list(profiles)
    if not 1 <= len(profiles) <= 2:
        raise ValueError("Use one or two profiles")
    for ssid, password in profiles:
        if ("\0" in ssid + password or not 1 <= len(ssid.encode()) <= 32 or
                not 8 <= len(password.encode()) <= 63):
            raise ValueError("Use 1..32 UTF-8 bytes for SSID and 8..63 for WPA2 passphrase")
    key = secrets.token_bytes(64)
    key_page = (key + struct.pack("<I", zlib.crc32(key, 0xffffffff))).ljust(4096, b"\xff")
    data = BytesIO()
    size, _ = check_size("0x30000")
    with NVS(data, size, Page.VERSION2, encrypt=True, key_input=key.hex()) as db:
        db.write_namespace("network")
        for i, (ssid, password) in enumerate(profiles):
            if packed:
                # Same atomic record as shared/wifi_profile.hpp. No physical device access.
                raw = bytes((i, len(ssid.encode()))) + ssid.encode() + password.encode("ascii")
                db.write_entry("ap" + str(i), raw.hex(), "hex2bin")
                continue
            db.write_entry("ssid" + str(i), ssid, "string")
            db.write_entry("pass" + str(i), password, "string")
    image = data.getvalue()
    if len(image) != 0x30000:
        raise ValueError("Unexpected NVS image size")
    return key_page, image


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blank-device", action="store_true",
                        help="Only for unprovisioned flash. Replacing cfg/nvs_keys destroys existing pairings.")
    args = parser.parse_args()
    if not args.blank_device:
        parser.error("Requires --blank-device. Do not replace the credentials of a paired unit.")
    directory = Path(__file__).resolve().parents[1] / ".local" / "first-boot"
    if directory.exists():
        parser.error("No overwrite allowed. Existing private images must be preserved.")
    profiles = []
    for index in range(2):
        ssid = input(f"2.4 GHz SSID {index+1} (blank to finish): ")
        if not ssid:
            break
        profiles.append((ssid, getpass("WPA2 passphrase: ")))
    keys, cfg = make_images(profiles)
    directory.mkdir(parents=True, exist_ok=False, mode=0o700)
    for file, blob in (("nvs_keys.bin", keys), ("cfg.bin", cfg)):
        with os.fdopen(os.open(directory / file, os.O_WRONLY | os.O_CREAT | os.O_EXCL |
                               getattr(os, "O_BINARY", 0), 0o600), "wb") as output:
            output.write(blob)
    print("Private images prepared locally. Keep both confidential. No hardware accessed.")
