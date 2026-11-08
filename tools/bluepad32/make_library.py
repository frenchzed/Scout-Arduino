#!/usr/bin/env python3
"""Builds the library Bluetooth game controllers need, in sketchbook/libraries/Scout32Bluepad32.

The firmware only uses it with CONTROLLERS set to 1, in sketchbook/Scout32MX1508/local_config.h (see gamepad.cpp).
Run this once before compiling that, and again after changing the pinned versions or the files next to this script:

    python3 tools/bluepad32/make_library.py

It downloads Bluepad32 (the controller support) and BTstack (the Bluetooth stack it runs on) at the commits
pinned below, and lays out the parts the Scout uses as an Arduino library. The library isn't committed: git
ignores it. Needs Python 3 and git, and an internet connection.

Bluepad32 is Apache-2.0. BTstack is free for non-commercial use only: see the LICENSE files the library keeps.
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
HERE = pathlib.Path(__file__).resolve().parent
OUT = ROOT / "sketchbook" / "libraries" / "Scout32Bluepad32"

# Bluepad32 5.0.0-beta0, and the BTstack commit it pins (its external/btstack submodule). Both target ESP-IDF 5.5,
# which the ESP32 Arduino core 3.3 is built on.
BLUEPAD32 = ("https://github.com/ricardoquesada/bluepad32.git", "80d6314e46f871719fbb4b721a2cc02227c4f369")
BTSTACK = ("https://github.com/bluekitchen/btstack.git", "8a8b616e04b07612a273978131efad32a083b1ed")

# Prepended to every source file: what ESP-IDF's menuconfig would define for Bluepad32 and BTstack's ESP32 port
CONFIG = '#include "scout_bt_config.h"\n'


def fetch(repo, commit, dest):
    """Downloads just that commit."""
    subprocess.run(["git", "init", "-q", str(dest)], check=True)
    subprocess.run(["git", "-C", str(dest), "fetch", "-q", "--depth", "1", repo, commit], check=True)
    subprocess.run(["git", "-C", str(dest), "-c", "advice.detachedHead=false", "checkout", "-q", "FETCH_HEAD"], check=True)
    got = subprocess.run(["git", "-C", str(dest), "rev-parse", "HEAD"], check=True, capture_output=True, text=True).stdout.strip()
    if got != commit:
        sys.exit(f"make_library.py: {repo} gave commit {got}, expected {commit}")


def put(src_file, dest, config=False):
    dest.parent.mkdir(parents=True, exist_ok=True)
    data = src_file.read_bytes()
    if config and src_file.suffix == ".c":
        data = CONFIG.encode() + data
    dest.write_bytes(data)


def patch(path, anchor, addition):
    text = path.read_text()
    if text.count(anchor) != 1:
        sys.exit(f"make_library.py: can't patch {path.name}, the code changed")
    path.write_text(text.replace(anchor, anchor + addition))


def build(bp, bt, src):
    # BTstack: its src/ keeps its folders, as files include "classic/..." and "ble/..."
    # Only the sources Bluepad32 uses are compiled: no audio, mesh, file transfer, serial port or network profiles.
    # btstack.h includes every header, so they're all kept.
    skip_dirs = {"mesh", "le-audio"}
    keep_c = {
        "classic": {"btstack_link_key_db_memory.c", "btstack_link_key_db_static.c", "btstack_link_key_db_tlv.c",
                    "device_id_server.c", "hid_host.c", "sdp_client.c", "sdp_server.c", "sdp_util.c"},
        "gatt-service": {"hids_host.c", "battery_service_client.c", "device_information_service_client.c",
                         "scan_parameters_service_client.c"},
    }
    for f in (bt / "src").rglob("*"):
        rel = f.relative_to(bt / "src")
        if not f.is_file() or f.suffix not in (".c", ".h"):
            continue
        if f.suffix == ".c" and (rel.parts[0] in skip_dirs or
                                 (f.parent.name in keep_c and f.name not in keep_c[f.parent.name])):
            continue
        put(f, src / rel, config=True)

    # Headers btstack.h includes from elsewhere: the SBC and LC3 codecs and the XML parser
    for f in [*(bt / "3rd-party/bluedroid").glob("*/include/*.h"), *(bt / "3rd-party/lc3-google/include").glob("*.h"),
              bt / "3rd-party/yxml/yxml.h"]:
        put(f, src / f.name)

    # The FreeRTOS run loop and the ESP32 port, at the top so their headers are found from any folder
    port = bt / "port/esp32/components/btstack"
    files = [*(bt / "platform/freertos").glob("btstack_run_loop_freertos.[ch]"),
             *(port / name for name in ["btstack_port_esp32.c", "hci_transport_esp32_vhci.c", "btstack_tlv_esp32.c"]),
             *(port / "include").glob("*.h"),
             *(bt / "platform/embedded" / name for name in ["hal_time_ms.h", "hci_dump_embedded_stdout.c",
                                                            "hci_dump_embedded_stdout.h"]),
             *(bt / "chipset/zephyr").glob("*.[ch]")]  # The port refers to it, for Nordic controllers only
    for f in files:
        put(f, src / f.name, config=True)

    # Keep the controller out of modem sleep, like Bluepad32's own ESP-IDF setup (CONFIG_BTDM_CTRL_MODEM_SLEEP=n).
    # With the core's setting (sleep on), the controller crashed at start-up in about 1 boot in 3.
    patch(src / "hci_transport_esp32_vhci.c", "    esp_vhci_host_register_callback(&vhci_host_cb);\n",
          "    esp_bt_sleep_disable(); // Scout32\n")

    # Bluetooth Classic only, as the Scout needs Bluetooth LE's memory for Wi-Fi and the camera (gamepad.cpp frees it).
    # The port would start the controller in the core's mode, both Classic and LE.
    patch(src / "hci_transport_esp32_vhci.c", "        esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();\n",
          "        bt_cfg.mode = ESP_BT_MODE_CLASSIC_BT; // Scout32\n")
    patch(src / "hci_transport_esp32_vhci.c", "    bt_mode = ESP_BT_MODE_CLASSIC_BT;\n#endif\n",
          "    bt_mode = ESP_BT_MODE_CLASSIC_BT; // Scout32\n")

    # micro-ecc, in its own folder as it has a generic types.h, found through a "uECC.h" at the top
    for f in (bt / "3rd-party/micro-ecc").iterdir():
        if f.suffix in (".c", ".h", ".inc"):
            put(f, src / "micro-ecc" / f.name, config=True)
    (src / "uECC.h").write_text('#include "micro-ecc/uECC.h"\n')

    # Bluepad32: headers at the top ("bt/uni_bt.h", "uni.h"), sources in bluepad32/.
    # Not compiled: its serial console, its own boards ("unijoysticle") and the other targets.
    bpc = bp / "src/components/bluepad32"
    for f in (bpc / "include").rglob("*.h"):
        put(f, src / f.relative_to(bpc / "include"))
    for f in bpc.rglob("*.c"):
        rel = f.relative_to(bpc).as_posix()
        if rel == "arch/uni_console_esp32.c" or "unijoysticle" in rel:
            continue
        if rel.startswith("arch/") and not rel.endswith("_esp32.c"):
            continue
        put(f, src / "bluepad32" / rel, config=True)

    for name in ["btstack_config.h", "scout_bt_config.h", "Scout32Bluepad32.h"]:
        shutil.copy(HERE / name, src / name)


def main():
    if shutil.which("git") is None:
        sys.exit("make_library.py: needs git")
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        bp, bt = tmp / "bluepad32", tmp / "btstack"
        print(f"Downloading Bluepad32 {BLUEPAD32[1][:10]} and BTstack {BTSTACK[1][:10]}...")
        fetch(*BLUEPAD32, bp)
        fetch(*BTSTACK, bt)
        # Bluepad32's fix for BTstack: accept a controller's connection when buffers are short
        for p in sorted((bp / "external/patches").glob("*.patch")):
            subprocess.run(["git", "-C", str(bt), "apply", str(p)], check=True)

        if OUT.exists():
            shutil.rmtree(OUT)
        src = OUT / "src"
        build(bp, bt, src)
        shutil.copy(bp / "LICENSE", OUT / "LICENSE-Bluepad32")
        shutil.copy(bt / "LICENSE", OUT / "LICENSE-BTstack")
        (OUT / "library.properties").write_text(
            "name=Scout32Bluepad32\n"
            "version=5.0.0\n"
            "author=Ricardo Quesada (Bluepad32), BlueKitchen GmbH (BTstack)\n"
            "maintainer=Scout32\n"
            "sentence=Bluepad32 and BTstack for the Scout32, generated by tools/bluepad32/make_library.py\n"
            "paragraph=Bluetooth game controllers on the ESP32. BTstack is free for non-commercial use only.\n"
            "category=Communication\n"
            "url=https://github.com/ricardoquesada/bluepad32\n"
            "architectures=esp32\n")
    print(f"Wrote {OUT.relative_to(ROOT)} ({sum(1 for _ in src.rglob('*.c'))} source files)")


if __name__ == "__main__":
    main()
