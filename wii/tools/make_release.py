#!/usr/bin/env python3
"""Makes Nookery for the Wii's release zip: the SD card's files (the
Homebrew Channel's apps/nookery folder) and the lobby server. No game data: players put their own disc image on
the card. The zip is the release's only download.

The build's symbols (nookery-wii-vVERSION-BUILD.elf.xz, for wii/tools/crash_report.py) go to a folder of their
own, ~/nookery-wii-symbols by default, not beside the zip: they are not attached to the release (players took
the .elf for what runs on the Wii), so keep them, one per release, to read its crash reports.

    wii/tools/make_release.py [--build build/wii] [--out build/release] [--symbols ~/nookery-wii-symbols]
                              [--allow-unlocked]

It refuses a build whose toolchain is not the locked one (the build folder's toolchain.json, written when it was
configured: wii/toolchain/README.md) unless --allow-unlocked is given.

The zip unpacks onto the SD card's root:
    apps/nookery/boot.dol, meta.xml, icon.png, lobby_servers.txt
    nookery-lobby-server/nookery_lobby.py, README.md   (for whoever runs one)
"""

import argparse
import json
import re
import lzma
import shutil
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default=str(ROOT / "build" / "wii"))
    ap.add_argument("--out", default=str(ROOT / "build" / "release"))
    ap.add_argument("--symbols", default=str(Path.home() / "nookery-wii-symbols"),
                    help="where the build's symbols go (kept, not released)")
    ap.add_argument("--allow-unlocked", action="store_true",
                    help="release a build whose toolchain is not wii/toolchain/wii.lock.json's")
    a = ap.parse_args()
    dol = Path(a.build) / "boot.dol"
    if not dol.is_file():
        print(f"{dol} is missing: build first (cmake --build --preset wii)", file=sys.stderr)
        return 1
    # The toolchain the build was configured with, against the lock (wii/cmake/Wii.cmake writes toolchain.json)
    tc_path = Path(a.build) / "toolchain.json"
    tc = json.loads(tc_path.read_text()) if tc_path.is_file() else None
    if not tc or not tc.get("locked"):
        why = ("; ".join(tc["problems"]) if tc else
               f"{tc_path} is missing (configured with NOOKERY_WII_TOOLCHAIN_CHECK=OFF, or before the lock)")
        if not a.allow_unlocked:
            print(f"the build's toolchain is not the locked one: {why}\n"
                  "python3 wii/tools/setup_toolchain.py installs it (wii/toolchain/README.md); configure and build "
                  "again, or pass --allow-unlocked", file=sys.stderr)
            return 1
        print(f"note: releasing with an unlocked toolchain: {why}", file=sys.stderr)
    else:
        print(f"toolchain: {tc['release']} ({tc['root']}), as locked")
    meta = ROOT / "wii" / "release" / "apps" / "nookery" / "meta.xml"
    version = re.search(r"<version>([^<]+)</version>", meta.read_text()).group(1)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    zpath = out / f"nookery-wii-v{version}.zip"
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        z.write(dol, "apps/nookery/boot.dol")
        z.write(meta, "apps/nookery/meta.xml")
        z.write(ROOT / "wii" / "release" / "apps" / "nookery" / "icon.png", "apps/nookery/icon.png")
        # the default lobby servers (wii/src/net/nk_servers.h's NK_SERVERS_DEFAULT)
        z.write(ROOT / "wii" / "release" / "apps" / "nookery" / "lobby_servers.txt",
                "apps/nookery/lobby_servers.txt")
        z.write(ROOT / "wii" / "server" / "nookery_lobby.py", "nookery-lobby-server/nookery_lobby.py")
        z.write(ROOT / "wii" / "server" / "README.md", "nookery-lobby-server/README.md")
        z.write(ROOT / "wii" / "README.md", "apps/nookery/README.md")
    print(zpath)

    # The build's symbols, kept apart from the zip (not released): what turns a crash report's addresses into
    # names (wii/tools/crash_report.py LOG --elf THIS). Named by the build id in the log's first line.
    elf = Path(a.build) / "nookery.elf"
    hdr = Path(a.build) / "generated" / "nk_build_id.h"
    build = re.search(r'NK_BUILD_ID "([^"]+)"', hdr.read_text()).group(1) if hdr.is_file() else "unknown"
    if build.endswith("-modified") or build == "unknown":
        print(f"note: build {build}: commit first, so a crash report can be matched to a commit", file=sys.stderr)
    sdir = Path(a.symbols).expanduser()
    sdir.mkdir(parents=True, exist_ok=True)
    spath = sdir / f"nookery-wii-v{version}-{build}.elf.xz"
    with elf.open("rb") as src, lzma.open(spath, "wb", preset=6) as dst:
        shutil.copyfileobj(src, dst)
    print(f"{spath} (symbols: keep, don't attach to the release)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
