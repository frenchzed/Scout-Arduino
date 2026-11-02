#!/usr/bin/env python3
"""Uploads a firmware to the Scout over Wi-Fi, waits for it to restart and confirms it's running.

    python3 tools/ota.py firmware.bin                       # Scout at http://192.168.4.1
    python3 tools/ota.py --url http://192.168.1.50 firmware.bin

firmware.bin is the sketch's .bin, e.g. from
    arduino-cli compile --fqbn esp32:esp32:esp32cam --output-dir build sketchbook/Scout32MX1508
which writes build/Scout32MX1508.ino.bin.

The password is read from sketchbook/Scout32MX1508/ota_password.h, or from the OTA_PASSWORD
environment variable. If the page has a password, set it in the SCOUT_PAGE_PASSWORD environment
variable. Loading the Scout's status once it's back confirms the new firmware:
without that, the Scout goes back to the previous one after 5 minutes.

Only needs Python 3, no extra modules.
"""
import argparse
import base64
import json
import os
import pathlib
import re
import sys
import time
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
PASSWORD_FILE = ROOT / "sketchbook" / "Scout32MX1508" / "ota_password.h"


def password():
    if os.environ.get("OTA_PASSWORD"):
        return os.environ["OTA_PASSWORD"]
    if PASSWORD_FILE.exists():
        m = re.search(r'#define\s+OTA_PASSWORD\s+"([^"]*)"', PASSWORD_FILE.read_text())
        if m:
            return m.group(1)
    sys.exit(f"ota.py: no password, set OTA_PASSWORD or create {PASSWORD_FILE.relative_to(ROOT)}")


def build_id(firmware):
    # The ELF's SHA-256 in the image's app description (esp_app_desc_t, after the 24-byte image header
    # and the 8-byte segment header). The Scout reports the first 16 hex digits as "firmware" in /status.
    if len(firmware) < 208 or firmware[0] != 0xE9 or firmware[32:36] != bytes.fromhex("3254cdab"):
        sys.exit("ota.py: that doesn't look like an ESP32 firmware (.bin)")
    return firmware[176:208].hex()[:16]


def get(url, timeout=5):
    headers = {}
    if os.environ.get("SCOUT_PAGE_PASSWORD"):  # Any user name works
        headers["Authorization"] = "Basic " + base64.b64encode(b"scout:" + os.environ["SCOUT_PAGE_PASSWORD"].encode()).decode()
    with urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=timeout) as r:
        return r.read().decode()


def status(base):
    """Loads the page for a token, then the status. Raises if the Scout can't be reached."""
    m = re.search(r"var token = '([0-9a-f]{32})'", get(base + "/"))
    if not m:
        raise RuntimeError("no token in the page")
    return json.loads(get(f"{base}/status?token={m.group(1)}"))


def main():
    ap = argparse.ArgumentParser(description="Update the Scout's firmware over Wi-Fi.")
    ap.add_argument("firmware", type=pathlib.Path, help="the sketch's .bin")
    ap.add_argument("--url", default="http://192.168.4.1", help="the Scout's address (default: %(default)s)")
    args = ap.parse_args()
    base = args.url.rstrip("/")
    firmware = args.firmware.read_bytes()
    new_id = build_id(firmware)

    before = status(base)
    print(f"Scout running firmware {before.get('firmware', '?')}, uploading {new_id} ({len(firmware)} bytes)")
    if before.get("firmware") == new_id:
        sys.exit("ota.py: the Scout already runs this firmware")
    token = re.search(r"var token = '([0-9a-f]{32})'", get(base + "/")).group(1)
    req = urllib.request.Request(f"{base}/update?token={token}", data=firmware, method="POST",
                                 headers={"X-OTA-Password": password(), "Content-Type": "application/octet-stream"})
    try:
        with urllib.request.urlopen(req, timeout=120) as r:
            print(r.read().decode())
    except urllib.error.HTTPError as e:
        sys.exit(f"ota.py: update failed, {e.code}: {e.read().decode()}")

    # Wait for the restart, then load the status, which also confirms the new firmware
    time.sleep(3)
    deadline = time.time() + 90
    while time.time() < deadline:
        try:
            after = status(base)
        except Exception:
            time.sleep(2)
            continue
        if after.get("firmware") == new_id:
            print(f"Scout back, running and confirmed firmware {new_id}")
            return
        sys.exit(f"ota.py: the Scout is back but runs firmware {after.get('firmware')}, not {new_id}: "
                 "it went back to the previous one, check the serial log")
    sys.exit(f"ota.py: the Scout didn't come back within 90 s. If the new firmware can't be reached, "
             "it goes back to the previous one within 5 minutes")


if __name__ == "__main__":
    main()
