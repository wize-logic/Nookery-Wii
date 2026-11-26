# The toolchain

What the Wii build is made with, pinned so that a fork builds the same bytes. The pins are in
[`wii.lock.json`](wii.lock.json): devkitPro's own Docker image `devkitpro/devkitppc:20260503` (devkitPPC r50,
GCC 16.1.0, libogc 3.1.0) by its index digest, and every file the build can use from it by sha256, in
[`devkitpro.x86_64.files`](devkitpro.x86_64.files) and [`devkitpro.aarch64.files`](devkitpro.aarch64.files)
(2312 files each).

- `wii/tools/setup_toolchain.py` installs the locked toolchain.
- `wii/tools/toolchain_check.py` compares an install with the lock.
- The build runs that check when it is configured, and `wii/tools/make_release.py` refuses a build whose toolchain
  is not the locked one.

## Installing it (Linux and WSL2)

```sh
python3 wii/tools/setup_toolchain.py      # into ~/devkitpro-nookery; no sudo, no pacman
python3 wii/tools/toolchain_check.py      # ends "matches the lock"; exit 0
cmake --preset wii
cmake --build --preset wii
```

`setup_toolchain.py` downloads one 336 MB layer of the image (aarch64: 328 MB) straight from Docker Hub's registry
(Docker is not needed), checks it against its digest, and unpacks only the build's 2312 files, each checked against
the lock, before the install is moved into place. Downloads are cached in `~/.cache/nookery-toolchain` (`--cache`).
Run again, it checks the install and leaves it alone; if a file differs, it installs again. It will not replace a
folder it did not make unless you pass `--force`. `--packages DIR` installs from devkitPro's own `.pkg.tar.zst`
archives instead, each checked against the lock's sha256.

The image is the one xi-on-anything's toolchain lock pins, so its layer cache works here too:
`--cache ~/.cache/xi-toolchain`.

## Which devkitPro the build uses

The `wii` preset's toolchain file, [`wii/cmake/toolchain.cmake`](../cmake/toolchain.cmake), takes the first of:

1. `DEVKITPRO`, when it has devkitPPC in it
2. `~/devkitpro-nookery`, the locked install
3. `/opt/devkitpro`, where devkitPro's installer puts it

If your shell sets `DEVKITPRO` to another install (devkitPro's installer does), that one wins: unset it, or point it
at `~/devkitpro-nookery`. The configure step says which one it took and whether it matches the lock.

## What is pinned

| Package | Version | Used for |
| --- | --- | --- |
| devkitppc-gcc | 16.1.0-1 | Compiling every object |
| devkitppc-binutils | 2.46.0-1 | as, ld, ar, objcopy: the link and `boot.dol` |
| devkitppc-newlib | 4.6.0.20260123-4 | The C library |
| devkitppc-crtls | 2.0.0-1 | crt0 and `rvl.ld`, under `wii/nookery.ld` |
| libogc | 3.1.0-1 | libogc, wiiuse, bte |
| libfat-ogc | 2.1.0-4 | `-lfat` |
| ppc-zlib | 1.3.1-1 | `-lz` (`ogc/remote.c`'s screenshots) |
| gamecube-tools | 1.0.7-1 | `elf2dol` (only that file is required) |
| devkitppc-cmake, ogc-cmake, wii-cmake, dkp-cmake-common-utils | 1.1.4-1, 1.3.0-1, 1.0.1-1, 1.5.3-1 | devkitPro's `Wii.cmake` and what it includes |
| wii-pkg-config | 0.28-5 | `powerpc-eabi-pkg-config`, which `ogc-common.cmake` requires |
| ppc-pkg-config, devkitppc-rules, wiiload, devkitPPC-gdb (optional) | 0.28-5, 1.2.1-1, 0.5.3-1, 14.1-2 | Not used by the build; a difference is only a note |

The host's CMake (3.25 or newer), Ninja and Python (3.10 or newer) are checked for a minimum version only: they do
not change the objects. The lock records the versions it was tested with (CMake 4.2.3, Ninja 1.13.2,
Python 3.14.4).

## The check

`python3 wii/tools/toolchain_check.py [--root DIR]` lists each package and each file that differs, and exits 1 when
something the build needs is missing or is not the locked file. When the build is configured, it runs with
`--brief` and its result is kept as `toolchain.json` in the build folder. `-DNOOKERY_WII_TOOLCHAIN_CHECK=` sets
what a difference does:

| Value | |
| --- | --- |
| `WARN` (the default) | A warning; the build goes on, and `make_release.py` refuses it unless given `--allow-unlocked` |
| `ERROR` | The configure stops |
| `OFF` | Not checked (`make_release.py` then refuses the build too) |

A copy of devkitPro that reports the right versions can still differ: a pacman install whose packages were rebuilt
or patched, or whose paths were rewritten, has other files under the same version numbers. The check compares the
files, not the version strings.

## Updating the lock

```sh
python3 wii/tools/setup_toolchain.py --relock TAG    # a devkitpro/devkitppc tag from Docker Hub
```

It rewrites the lock's devkitPro part and both file lists from that image's pacman database; the host part and the
notes are kept. Build and test a release with the new compiler before committing the new lock. To add or drop a
package, edit `WII_PACKAGES` in `setup_toolchain.py` and relock.

## What is not pinned

See `not_pinned` in the lock: devkitPro's package server refuses scripted downloads (the archives' sha256 are
recorded, but the install comes from the image), the host tools are checked for a minimum version only, and
Dolphin, the Homebrew Channel and the console's IOS are not recorded.
