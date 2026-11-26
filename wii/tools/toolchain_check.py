#!/usr/bin/env python3
"""Compare a devkitPro install and the host's tools with the Wii build's lock (wii/toolchain/wii.lock.json).

    python3 wii/tools/toolchain_check.py [--root DIR] [--show N] [--json FILE] [--brief]

devkitPro is --root, else where wii/cmake/toolchain.cmake finds it: DEVKITPRO, else ~/devkitpro-nookery (the install
wii/tools/setup_toolchain.py makes), else /opt/devkitpro. Every locked file is compared by its sha256. Exits 1 when
something the build needs is missing or is not the locked file; an optional package that differs, or a host tool of
another version, is only a note. --json writes the result (the Wii build keeps it as build/wii/toolchain.json, and
wii/tools/make_release.py reads it). --brief prints only the summary (as the build's configure step does).
"""

import argparse
import collections
import json
import os
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import wii_lock  # noqa: E402


def candidates():
    """[(root, how it was found)], in wii/cmake/toolchain.cmake's order"""
    out = []
    env = os.environ.get('DEVKITPRO')
    if env:
        out.append((Path(env), 'DEVKITPRO'))
    out.append((wii_lock.DEFAULT_PREFIX, "setup_toolchain.py's install"))
    out.append((Path('/opt/devkitpro'), 'the standard place'))
    return out


def find_root():
    for c, why in candidates():
        if (c / 'devkitPPC/bin/powerpc-eabi-gcc').exists():
            return c.resolve(), why
    return None, None


def check(root, how, show, say):
    """{'locked': bool, 'problems': [...], 'notes': [...], ...}; say(line) prints the report"""
    lock = wii_lock.load()
    dk = lock['devkitpro']
    arch = wii_lock.host_arch()
    problems, notes = [], []
    say(f'wii/toolchain/wii.lock.json: {dk["release"]} ({dk["image"]["repository"]}:{dk["image"]["tag"]}), for {arch}')

    gcc = ogc = None
    say('\ndevkitPro')
    if not root:
        say('  not found (DEVKITPRO, ~/devkitpro-nookery, /opt/devkitpro): python3 wii/tools/setup_toolchain.py')
        problems.append('devkitPro not found')
    else:
        stamp = root / wii_lock.STAMP
        made = (' (installed by setup_toolchain.py: ' + json.loads(stamp.read_text()).get('release', '?') + ')'
                if stamp.exists() else ' (not installed by setup_toolchain.py)')
        say(f'  {root}, found by {how}{made}')
        gcc, ogc = wii_lock.gcc_version(root), wii_lock.libogc_version(root)
        for label, got, want in (('powerpc-eabi-gcc', gcc, dk['versions']['gcc']),
                                 ('libogc', ogc, dk['versions']['libogc'])):
            state = 'ok' if got == want else f'DIFFERS: locked {want}'
            say(f'  {label:<24} {got or "missing":<22} {state}')
            if got != want:
                problems.append(f'{label} {got or "missing"}, locked {want}')
        if arch not in dk['platforms']:
            say(f'  no file list for {arch} in the lock: only the versions above were compared')
            notes.append(f'devkitPro files not compared ({arch})')
        else:
            res = wii_lock.check_tree(root, wii_lock.read_manifest(lock, arch))
            say(f'  {"package":<24} {"locked":<22} files')
            for p in dk['packages']:
                r = res.get(p['name'], {'files': 0, 'bad': []})
                ver = p['versions'].get(arch, '?')
                kind = 'required' if p['required'] else 'optional'
                if not r['bad']:
                    say(f'  {p["name"]:<24} {ver:<22} ok ({r["files"]})')
                    continue
                counts = collections.Counter(w for _p, w in r['bad'])
                summary = ', '.join(f'{n} {w}' for w, n in counts.most_common())
                say(f'  {p["name"]:<24} {ver:<22} {kind}: {summary} of {r["files"]}')
                for path, what in r['bad'][:show]:
                    say(f'      {path}: {what}')
                if len(r['bad']) > show:
                    say(f'      ... {len(r["bad"]) - show} more (--show N)')
                # (a required package of which the build uses only some files: only those are required)
                needed = p.get('files_needed')
                if p['required'] and needed:
                    used = [f'{path} {what}' for path, what in r['bad'] if path in needed]
                    if used:
                        problems.append(f'{p["name"]}: ' + ', '.join(used))
                    others = len(r['bad']) - len(used)
                    if others:
                        notes.append(f'{p["name"]}: {others} file(s) the build does not use (it uses '
                                     f'{", ".join(needed)})')
                else:
                    (problems if p['required'] else notes).append(f'{p["name"]}: {summary}')

    say('\nHost tools')
    for t in lock['host']['tools']:
        path = shutil.which(t['name'])
        got = wii_lock.tool_version(path) if path else None
        kind = 'required' if t['required'] else 'optional'
        if got is None:
            state = f'MISSING ({kind})' if t['required'] else f'missing ({kind})'
            (problems if t['required'] else notes).append(f'{t["name"]} missing')
        elif t['min'] and wii_lock.version_tuple(got) < wii_lock.version_tuple(t['min']):
            state = f'TOO OLD: needs {t["min"]} or newer'
            (problems if t['required'] else notes).append(f'{t["name"]} {got}, needs {t["min"]}')
        elif got != t['tested']:
            state = f'ok (the lock was tested with {t["tested"]})'
        else:
            state = 'ok'
        say(f'  {t["name"]:<24} {got or "-":<22} {state}')

    say('')
    for n in notes:
        say('note: ' + n)
    for p in problems:
        say('PROBLEM: ' + p)
    return {'locked': not problems, 'release': dk['release'], 'image': dk['image'], 'arch': arch,
            'root': str(root) if root else None, 'found_by': how, 'gcc': gcc, 'libogc': ogc,
            'problems': problems, 'notes': notes}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument('--root', help='the devkitPro root to check (default: as wii/cmake/toolchain.cmake finds it)')
    ap.add_argument('--show', type=int, default=5, help='files listed per package that differs (default %(default)s)')
    ap.add_argument('--json', metavar='FILE', help='also write the result as JSON')
    ap.add_argument('--brief', action='store_true', help='print only the summary')
    a = ap.parse_args()
    if a.root:
        root, how = Path(a.root).expanduser().resolve(), '--root'
        if not (root / 'devkitPPC/bin/powerpc-eabi-gcc').exists():
            root, how = None, None
    else:
        root, how = find_root()
    lines = []
    res = check(root, how, a.show, lines.append if a.brief else print)
    if a.json:
        out = Path(a.json)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(res, indent=1) + '\n')
    if a.brief:
        for line in lines:
            if line.startswith(('note: ', 'PROBLEM: ')):
                print(line)
    if res['problems']:
        print(f'toolchain_check: {len(res["problems"])} problem(s) with what the build needs: '
              'python3 wii/tools/setup_toolchain.py installs the locked devkitPro (wii/toolchain/README.md)')
        return 1
    print(f'toolchain_check: {res["root"]} matches the lock ({res["release"]})'
          + (f', {len(res["notes"])} note(s)' if res['notes'] else ''))
    return 0


if __name__ == '__main__':
    sys.exit(main())
