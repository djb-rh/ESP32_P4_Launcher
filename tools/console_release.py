#!/usr/bin/env python3
"""
Prepares a console release: the Tab5 launcher of this branch (tab5-console: upstream's launcher + the Tab5
gamepad driver, updates read from djb-rh/ESP32_P4_Launcher) for Settings -> Update on the consoles.

    python3 tools/console_release.py [--out build/console-release] [--bridge BRIDGE.bin BRIDGE_VERSION]

Build first:  cd launcher && idf.py -B build_m5stack_tab5 -DLX_BOARD=m5stack_tab5 build

Writes into --out, and publishes nothing:
  lx_tab5.bin                       the update image (what Settings -> Update downloads)
  launcher_m5stack_tab5_full.bin    bootloader + partition table + launcher, for a first install over USB at 0
  latest2.json, latest.json         what the consoles read (lx_update_net.c); the same text in both
and prints the `gh release create` line that would publish them. Try the image on a console before that:
whatever is published reaches every console whose owner presses Update.

A launcher over 3 MB can't go to a console still on the old flash layout (a launcher before 0.38). Such a
console is offered nothing, unless --bridge names a console build of 0.38 or later that fits in 3 MB (it moves
the console to the big layout, and the next Update brings this release): then "boards" names the bridge and
"boards_big" this image, as upstream's tools/make_release.py does.

The Wi-Fi chip (C6) firmware is not offered: the consoles keep the one they have (esp_hosted 2.12.13).
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPO = "djb-rh/ESP32_P4_Launcher"
BOARD = "m5stack_tab5"
OLD_SLOT = 0x300000


def entry(tag, name, data):
    return {"url": f"https://github.com/{REPO}/releases/download/{tag}/{name}", "size": len(data),
            "sha256": hashlib.sha256(data).hexdigest()}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "console-release"))
    ap.add_argument("--bridge", nargs=2, metavar=("IMAGE", "VERSION"),
                    help="a console launcher of 0.38+ that fits in 3 MB, and its version, for consoles on the old layout")
    args = ap.parse_args()
    header = open(os.path.join(ROOT, "components", "lx_common", "include", "lx_common.h")).read()
    version = re.search(r'LX_LAUNCHER_VERSION\s+"([^"]+)"', header).group(1)
    if not re.fullmatch(r"\d+\.\d+\.\d+-c\d+", version):
        raise SystemExit(f"LX_LAUNCHER_VERSION is {version}: a console build is <upstream's version>-c<number>")
    tag = f"console-v{version}"
    build = os.path.join(ROOT, "launcher", f"build_{BOARD}")
    image = os.path.join(build, f"launcher_{BOARD}.bin")
    data = open(image, "rb").read()
    if version.encode() not in data:
        raise SystemExit(f"{image} is not version {version}: rebuild it")
    if b"github.com/" + REPO.encode() not in data:
        raise SystemExit(f"{image} does not read its updates from {REPO}: not this branch's build")
    os.makedirs(args.out, exist_ok=True)
    files = ["lx_tab5.bin", f"launcher_{BOARD}_full.bin"]
    shutil.copyfile(image, os.path.join(args.out, files[0]))
    subprocess.run([sys.executable, "-m", "esptool", "--chip", "esp32p4", "merge-bin", "-o",
                    os.path.abspath(os.path.join(args.out, files[1])), "@flash_args"],
                   cwd=build, check=True, stdout=subprocess.DEVNULL)
    mine = entry(tag, files[0], data)
    manifest = {"version": version, "boards": {}, "boards_big": {}}
    if len(data) <= OLD_SLOT:
        manifest["boards"][BOARD] = mine
    else:
        manifest["boards_big"][BOARD] = mine
        if args.bridge:
            bdata = open(args.bridge[0], "rb").read()
            if len(bdata) > OLD_SLOT:
                raise SystemExit(f"--bridge: {len(bdata):#x} bytes is over 3 MB")
            if args.bridge[1].encode() not in bdata:
                raise SystemExit(f"--bridge: the image is not version {args.bridge[1]}")
            shutil.copyfile(args.bridge[0], os.path.join(args.out, "lx_tab5_bridge.bin"))
            files.append("lx_tab5_bridge.bin")
            manifest["boards"][BOARD] = {"version": args.bridge[1], **entry(tag, "lx_tab5_bridge.bin", bdata)}
        else:
            print(f"note: {len(data):#x} bytes is over 3 MB and no --bridge: a console on the old flash layout "
                  f"(a launcher before 0.38) is offered nothing")
    text = json.dumps(manifest, separators=(",", ":"))
    if len(text) > 4095:
        raise SystemExit(f"latest.json is {len(text)} bytes: launchers up to 0.38 read only 4095")
    for name in ("latest2.json", "latest.json"):
        with open(os.path.join(args.out, name), "w") as f:
            f.write(text)
        files.append(name)
    print(json.dumps(manifest, indent=2))
    assets = " ".join(f'"{args.out}/{n}"' for n in files)
    print(f"\nto publish (after trying {files[0]} on a console):\n"
          f"gh release create {tag} -R {REPO} --target tab5-console --latest "
          f"--title \"Console launcher {version}\" {assets}")


if __name__ == "__main__":
    main()
