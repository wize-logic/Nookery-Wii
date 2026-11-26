#!/usr/bin/env python3
"""Install the Wii build's toolchain as wii/toolchain/wii.lock.json pins it (wii/toolchain/README.md). No pacman,
no sudo.

  python3 wii/tools/setup_toolchain.py [--prefix DIR]
        devkitPPC, libogc and the rest of the lock's packages (devkitPPC r50 with GCC 16.1.0, libogc 3.1.0, libfat,
        zlib, elf2dol, devkitPro's CMake files) into DIR (default ~/devkitpro-nookery, which wii/cmake/toolchain.cmake
        finds without DEVKITPRO). They come from devkitPro's own Docker image, pinned by digest (devkitpro/devkitppc
        on Docker Hub), read straight from the registry: every layer is checked against its digest and every file
        against the lock's list (wii/toolchain/devkitpro.<arch>.files) before the install is moved into place. Run
        again, it checks the install and leaves it alone
  python3 wii/tools/setup_toolchain.py --packages DIR [--prefix DIR]
        the same packages from devkitPro's own archives (*.pkg.tar.zst, by name as the lock lists them: downloaded in
        a browser from pkg.devkitpro.org, or a pacman cache), each checked against the lock's sha256
  python3 wii/tools/setup_toolchain.py --relock TAG
        rewrite the lock's devkitPro part and its file lists from devkitpro/devkitppc:TAG (wii/toolchain/README.md,
        "Updating the lock"); the rest of the lock is kept

Downloads are cached by digest in $XDG_CACHE_HOME/nookery-toolchain (default ~/.cache/nookery-toolchain; --cache).
Linux on x86_64 or aarch64 (WSL2 included). Standard library only (Python 3.14 reads the .pkg.tar.zst archives
itself; older Pythons need the zstd command for --packages).
"""

import argparse
import gzip
import hashlib
import io
import json
import os
import posixpath
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.error
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import wii_lock  # noqa: E402

ROOT = wii_lock.ROOT
REGISTRY = 'https://registry-1.docker.io'
AUTH = 'https://auth.docker.io/token?service=registry.docker.io&scope=repository:{repo}:pull'
INDEX_TYPES = ('application/vnd.oci.image.index.v1+json, application/vnd.docker.distribution.manifest.list.v2+json, '
               'application/vnd.oci.image.manifest.v1+json, application/vnd.docker.distribution.manifest.v2+json')
DKP_IN_IMAGE = 'opt/devkitpro/'
IMAGE_ARCH = {'amd64': 'x86_64', 'arm64': 'aarch64'}
PKG_SERVER = {'dkp-libs': 'https://pkg.devkitpro.org/packages/{f}',
              'dkp-linux': 'https://pkg.devkitpro.org/packages/linux/{arch}/{f}'}

# What the Wii build takes from devkitPro, by package (the lock's list; --relock reads their versions from the image):
# (name, required, what for[, the only files of it the build uses])
WII_PACKAGES = [
    ('devkitppc-gcc', True, 'the compiler of every object (gcc, g++, their libraries)'),
    ('devkitppc-binutils', True, 'as, ld, ar, objcopy: the link and boot.dol'),
    ('devkitppc-newlib', True, 'the C library (libc, libm)'),
    ('devkitppc-crtls', True, 'crt0 and rvl.ld, the link script wii/nookery.ld builds on'),
    ('libogc', True, 'libogc, libwiiuse, libbte and their headers'),
    ('libfat-ogc', True, '-lfat: the SD card and USB storage'),
    ('ppc-zlib', True, '-lz: ogc/remote.c\'s screenshots'),
    ('gamecube-tools', True, 'elf2dol, which makes boot.dol', ['tools/bin/elf2dol']),
    ('devkitppc-cmake', True, 'cmake/devkitPPC.cmake, under Wii.cmake'),
    ('ogc-cmake', True, 'cmake/ogc-common.cmake and Platform/libogc.cmake, under Wii.cmake'),
    ('wii-cmake', True, 'cmake/Wii.cmake, the toolchain file wii/cmake/toolchain.cmake includes'),
    ('dkp-cmake-common-utils', True, 'the helpers every devkitPro toolchain file includes (Platform/Generic-dkP.cmake)'),
    ('wii-pkg-config', True, 'powerpc-eabi-pkg-config, which ogc-common.cmake requires'),
    ('ppc-pkg-config', False, 'the portlibs/ppc pkg-config wrapper: not used by the build'),
    ('devkitppc-rules', False, "devkitPPC's make rules: not used by the CMake build"),
    ('wiiload', False, 'sends boot.dol to the Homebrew Channel over the network'),
    ('devkitPPC-gdb', False, 'gdb against Dolphin\'s stub or a console'),
]


def log(*a):
    print(*a, flush=True)


def cache_dir(arg):
    if arg:
        return Path(arg).expanduser()
    base = os.environ.get('XDG_CACHE_HOME') or str(Path.home() / '.cache')
    return Path(base) / 'nookery-toolchain'


# --- downloads ---------------------------------------------------------------------------------------------------

def http_get(url, headers=None, out=None, expect=None, size=None, label=None):
    """bytes, or (out given) the file written; expect: its sha256 (hex), checked before it is kept"""
    req = urllib.request.Request(url, headers=dict(headers or {}, **{'User-Agent': 'nookery-toolchain-setup'}))
    for attempt in range(4):
        try:
            with urllib.request.urlopen(req, timeout=120) as r:
                if out is None:
                    return r.read()
                part = out.with_name(out.name + '.part')
                h, n, last = hashlib.sha256(), 0, 0.0
                total = size or int(r.headers.get('Content-Length') or 0)
                with open(part, 'wb') as f:
                    while True:
                        b = r.read(1 << 20)
                        if not b:
                            break
                        f.write(b)
                        h.update(b)
                        n += len(b)
                        if label and time.time() - last > 5:
                            last = time.time()
                            pct = f' ({100 * n // total}%)' if total else ''
                            log(f'  {label}: {n / 1e6:.0f} MB{pct}')
                if expect and h.hexdigest() != expect:
                    part.unlink()
                    raise SystemExit(f'{url}: sha256 {h.hexdigest()}, the lock says {expect}')
                part.replace(out)
                return out
        except urllib.error.HTTPError as e:
            if e.code in (401, 403, 404) or attempt == 3:
                raise SystemExit(f'{url}: HTTP {e.code} {e.reason}')
        except (urllib.error.URLError, TimeoutError, ConnectionError) as e:
            if attempt == 3:
                raise SystemExit(f'{url}: {e}')
        time.sleep(2 * (attempt + 1))


def cached(cache, digest, fetch, label):
    """cache/blobs/<digest>: kept when its sha256 still matches, else fetched again by fetch(path)"""
    algo, hexd = digest.split(':', 1) if ':' in digest else ('sha256', digest)
    p = cache / 'blobs' / f'{algo}-{hexd}'
    if p.exists():
        if wii_lock.sha256_file(p) == hexd:
            log(f'  {label}: cached')
            return p
        p.unlink()
    p.parent.mkdir(parents=True, exist_ok=True)
    fetch(p)
    return p


class Registry:
    """Docker Hub's registry API, anonymously (the pull a `docker pull` makes), for one repository"""

    def __init__(self, repo):
        self.repo, self.tok = repo, None

    def headers(self, accept=None):
        if not self.tok:
            self.tok = json.loads(http_get(AUTH.format(repo=self.repo)))['token']
        h = {'Authorization': 'Bearer ' + self.tok}
        if accept:
            h['Accept'] = accept
        return h

    def manifest(self, ref, digest=None):
        """(json, bytes, its sha256 digest); with digest, checked against it"""
        body = http_get(f'{REGISTRY}/v2/{self.repo}/manifests/{ref}', self.headers(INDEX_TYPES))
        got = 'sha256:' + hashlib.sha256(body).hexdigest()
        if digest and got != digest:
            raise SystemExit(f'{self.repo}@{ref}: digest {got}, the lock says {digest}')
        return json.loads(body), body, got

    def blob(self, cache, digest, size=None, label=None):
        return cached(cache, digest, lambda p: http_get(f'{REGISTRY}/v2/{self.repo}/blobs/{digest}', self.headers(),
                                                         out=p, expect=digest.split(':', 1)[1], size=size,
                                                         label=label), label or digest[:19])


# --- extraction ----------------------------------------------------------------------------------------------------

def open_tar(path):
    """a tar stream for a layer (.tar+gzip) or a package (.pkg.tar.zst / .xz)"""
    name = str(path)
    if name.endswith('.zst'):
        try:
            return tarfile.open(name, 'r|zst')
        except (tarfile.CompressionError, ValueError):
            if not shutil.which('zstd'):
                raise SystemExit(f'{name}: this Python cannot read zstd and there is no zstd command')
            proc = subprocess.Popen(['zstd', '-dc', name], stdout=subprocess.PIPE)
            return tarfile.open(fileobj=proc.stdout, mode='r|')
    with open(path, 'rb') as f:
        magic = f.read(6)
    if magic[:2] == b'\x1f\x8b':
        return tarfile.open(name, 'r|gz')
    if magic == b'\xfd7zXZ\x00':
        return tarfile.open(name, 'r|xz')
    return tarfile.open(name, 'r|')


def rel_path(name, strip):
    name = name[2:] if name.startswith('./') else name
    name = name.lstrip('/')
    return name[len(strip):] if name.startswith(strip) else None


def remove(p):
    if p.is_symlink() or p.is_file():
        p.unlink()
    elif p.is_dir():
        shutil.rmtree(p)


def extract(archives, entries, dest, strip=DKP_IN_IMAGE):
    """The manifest's files from the archives (in order: a later one's file replaces an earlier one's; OCI whiteouts
    honoured) into dest, each regular file checked against its sha256 as it is written"""
    want = {path: (digest, mode) for digest, mode, _pkg, path in entries}
    done = set()
    for arc in archives:
        with open_tar(arc) as t:
            for m in t:
                rel = rel_path(m.name, strip)
                if rel is None:
                    continue
                d, base = posixpath.split(rel)
                if base == '.wh..wh..opq':
                    for p in [p for p in done if p.startswith(d + '/')]:
                        remove(dest / p)
                        done.discard(p)
                    continue
                if base.startswith('.wh.'):
                    gone = posixpath.join(d, base[4:])
                    for p in [p for p in done if p == gone or p.startswith(gone + '/')]:
                        remove(dest / p)
                        done.discard(p)
                    continue
                if rel not in want:
                    continue
                digest, mode = want[rel]
                out = dest / rel
                out.parent.mkdir(parents=True, exist_ok=True)
                if out.exists() or out.is_symlink():
                    remove(out)
                if m.issym():
                    os.symlink(m.linkname, out)
                elif m.islnk():
                    src = rel_path(m.linkname, strip)
                    if src not in done:
                        raise SystemExit(f'{arc}: {rel} is a hard link to {m.linkname}, which is not in the lock')
                    try:
                        os.link(dest / src, out)
                    except OSError:
                        shutil.copy2(dest / src, out)
                elif m.isfile():
                    h = hashlib.sha256()
                    src = t.extractfile(m)
                    with open(out, 'wb') as f:
                        while True:
                            b = src.read(1 << 20)
                            if not b:
                                break
                            f.write(b)
                            h.update(b)
                    if h.hexdigest() != digest:
                        raise SystemExit(f'{arc}: {rel} has sha256 {h.hexdigest()}, the lock says {digest}')
                    os.chmod(out, mode & 0o7777)
                else:
                    continue
                done.add(rel)
    missing = sorted(set(want) - done)
    if missing:
        raise SystemExit(f'{len(missing)} locked files were not in the archives, e.g. {missing[:5]}')


def verify(root, entries):
    res = wii_lock.check_tree(root, entries)
    bad = [(pkg, path, what) for pkg, r in res.items() for path, what in r['bad']]
    return res, bad


# --- the devkitPro install -----------------------------------------------------------------------------------------

def stamp_for(lock, arch, source):
    plat = lock['devkitpro']['platforms'][arch]
    return {'release': lock['devkitpro']['release'], 'arch': arch, 'files_sha256': plat['files_sha256'],
            'source': source}


def install_devkitpro(a, lock):
    arch = wii_lock.host_arch()
    if sys.platform != 'linux':
        raise SystemExit('setup_toolchain.py installs on Linux (WSL2 on Windows). On macOS: devkitPro\'s pacman with '
                         'the lock\'s package versions (wii/toolchain/README.md)')
    entries = wii_lock.read_manifest(lock, arch)
    plat = lock['devkitpro']['platforms'][arch]
    prefix = Path(a.prefix).expanduser().absolute()
    want = stamp_for(lock, arch, 'packages' if a.packages else 'image')
    stamp = prefix / wii_lock.STAMP
    have = json.loads(stamp.read_text()) if stamp.exists() else None

    if prefix.exists() and any(prefix.iterdir()):
        if have and all(have.get(k) == want[k] for k in ('release', 'arch', 'files_sha256')) and not a.reinstall:
            log(f'devkitPro: {prefix} has the locked install ({have["release"]}); checking its files')
            _res, bad = verify(prefix, entries)
            if not bad:
                log(f'devkitPro: all {len(entries)} locked files match: nothing to do')
                return prefix
            log(f'devkitPro: {len(bad)} files differ from the lock (e.g. {bad[0][1]}: {bad[0][2]}); installing again')
        elif not have and not a.force:
            raise SystemExit(f'{prefix} exists and was not made by this script: give another --prefix, or --force to '
                             'replace it')

    cache = cache_dir(a.cache)
    if a.packages:
        archives = []
        for p in lock['devkitpro']['packages']:
            if not any(path_pkg == p['name'] for _d, _m, path_pkg, _p in entries):
                continue
            arc = p['archives'].get(arch) or p['archives'].get('any')
            if not arc:
                raise SystemExit(f'the lock has no archive of {p["name"]} for {arch}')
            f = Path(a.packages).expanduser() / arc['filename']
            if not f.exists():
                raise SystemExit(f'{f}: missing ({arc["url"]}, sha256 {arc["sha256"]})')
            got = wii_lock.sha256_file(f)
            if got != arc['sha256']:
                raise SystemExit(f'{f}: sha256 {got}, the lock says {arc["sha256"]}')
            log(f'  {arc["filename"]}: sha256 matches the lock')
            archives.append(f)
    else:
        img = lock['devkitpro']['image']
        reg = Registry(img['repository'])
        log(f'devkitPro: {img["repository"]}:{img["tag"]} ({img["index_digest"][:19]}...) for {arch}, from the registry')
        index, _b, _d = reg.manifest(img['index_digest'], img['index_digest'])
        man_digest = plat['manifest_digest']
        if not any(m['digest'] == man_digest for m in index.get('manifests', [])):
            raise SystemExit(f'the image index has no manifest {man_digest}')
        man, _b, _d = reg.manifest(man_digest, man_digest)
        layer_digests = [l['digest'] for l in man['layers']]
        archives = []
        for l in plat['layers']:
            if not l['needed']:
                continue
            if l['digest'] not in layer_digests:
                raise SystemExit(f'the image manifest has no layer {l["digest"]}')
            label = f'layer {l["digest"][7:19]} ({l["size"] / 1e6:.0f} MB)'
            archives.append(reg.blob(cache, l["digest"], l["size"], label))

    stage = prefix.with_name(prefix.name + '.partial')
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True)
    log(f'devkitPro: extracting {len(entries)} files into {stage}')
    extract(archives, entries, stage)
    _res, bad = verify(stage, entries)
    if bad:
        raise SystemExit(f'{len(bad)} files differ from the lock after extraction, e.g. {bad[:3]}')
    (stage / wii_lock.STAMP).write_text(json.dumps(want, indent=1) + '\n')
    if prefix.exists():
        old = prefix.with_name(prefix.name + '.old')
        if old.exists():
            shutil.rmtree(old)
        prefix.rename(old)
        stage.rename(prefix)
        shutil.rmtree(old)
    else:
        stage.rename(prefix)
    gcc = wii_lock.gcc_version(prefix)
    if gcc != lock['devkitpro']['versions']['gcc']:
        raise SystemExit(f'{prefix}: powerpc-eabi-gcc says {gcc!r}, the lock {lock["devkitpro"]["versions"]["gcc"]}')
    log(f'devkitPro: installed in {prefix} (powerpc-eabi-gcc {gcc}, libogc {wii_lock.libogc_version(prefix)}); '
        'all files match the lock')
    return prefix


def print_env(prefix):
    if prefix == wii_lock.DEFAULT_PREFIX.absolute():
        log(f'\nwii/cmake/toolchain.cmake finds {prefix} when DEVKITPRO is not set.')
    else:
        log('\nTo build with it, set before configuring:')
        log(f'  export DEVKITPRO={prefix}')
        log('  export DEVKITPPC=$DEVKITPRO/devkitPPC')
    cur = os.environ.get('DEVKITPRO')
    if cur and Path(cur).absolute() != prefix:
        log(f'Note: DEVKITPRO is {cur} in this shell, and the build uses it first: change it (or unset it) to use '
            'this install')


# --- --relock: the lock's devkitPro part from an image ---------------------------------------------------------------

def parse_desc(text):
    out, key = {}, None
    for line in text.splitlines():
        if line.startswith('%') and line.endswith('%'):
            key = line[1:-1]
            out[key] = []
        elif line and key:
            out[key].append(line)
    return out


def read_pacman(layers):
    """(local: {name: (version, [paths under the root])}, sync: {name: (repo, desc)}) from the image's pacman db"""
    local_desc, local_files, sync = {}, {}, {}
    db = DKP_IN_IMAGE + 'pacman/var/lib/pacman/'
    for layer in layers:
        with open_tar(layer) as t:
            for m in t:
                n = m.name[2:] if m.name.startswith('./') else m.name
                if not n.startswith(db) or not m.isfile():
                    continue
                rest = n[len(db):]
                if rest.startswith('local/') and rest.count('/') == 2:
                    _l, entry, fname = rest.split('/')
                    if fname in ('desc', 'files'):
                        data = t.extractfile(m).read().decode()
                        (local_desc if fname == 'desc' else local_files)[entry] = data
                elif rest.startswith('sync/') and rest.endswith('.db'):
                    repo = rest[5:-3]
                    raw = t.extractfile(m).read()
                    with tarfile.open(fileobj=io.BytesIO(gzip.decompress(raw) if raw[:2] == b'\x1f\x8b' else raw)) as s:
                        for e in s:
                            if e.isfile() and e.name.endswith('/desc'):
                                d = parse_desc(s.extractfile(e).read().decode())
                                sync[d['NAME'][0]] = (repo, d)
    local = {}
    for entry, text in local_desc.items():
        d = parse_desc(text)
        files = parse_desc(local_files.get(entry, '')).get('FILES', [])
        local[d['NAME'][0]] = (d['VERSION'][0], [f[len(DKP_IN_IMAGE):] for f in files
                                                  if f.startswith(DKP_IN_IMAGE) and not f.endswith('/')])
    return local, sync


def hash_layers(layers, wanted):
    """{path: (digest or '@target', mode, layer index)} for the wanted paths, the last layer's copy winning"""
    out = {}
    for i, layer in layers:
        with open_tar(layer) as t:
            for m in t:
                rel = rel_path(m.name, DKP_IN_IMAGE)
                if rel is None:
                    continue
                d, base = posixpath.split(rel)
                if base.startswith('.wh.'):
                    gone = d if base == '.wh..wh..opq' else posixpath.join(d, base[4:])
                    for p in [p for p in out if p == gone or p.startswith(gone + '/')]:
                        del out[p]
                    continue
                if rel not in wanted:
                    continue
                if m.issym():
                    out[rel] = ('@' + m.linkname, 0o777, i)
                elif m.islnk():
                    src = rel_path(m.linkname, DKP_IN_IMAGE)
                    out[rel] = (out[src][0], m.mode & 0o7777, i)
                elif m.isfile():
                    h = hashlib.sha256()
                    f = t.extractfile(m)
                    for b in iter(lambda: f.read(1 << 20), b''):
                        h.update(b)
                    out[rel] = (h.hexdigest(), m.mode & 0o7777, i)
    return out


def relock(a, lock):
    repo = lock['devkitpro']['image']['repository']
    reg = Registry(repo)
    cache = cache_dir(a.cache)
    index, _b, index_digest = reg.manifest(a.relock)
    log(f'{repo}:{a.relock} is {index_digest}')
    # (the same image again, with another package list: the layers the lock already knows hold none of devkitPro's
    # files are not downloaded; a packaged file found in none of the others stops the relock, so nothing is missed)
    same = lock['devkitpro']['image'].get('index_digest') == index_digest
    plats, packages, versions = {}, {}, {}
    for m in index['manifests']:
        p = m.get('platform', {})
        arch = IMAGE_ARCH.get(p.get('architecture'))
        if p.get('os') != 'linux' or not arch:
            continue
        man, _b, _d = reg.manifest(m['digest'], m['digest'])
        known = lock['devkitpro']['platforms'].get(arch, {}) if same else {}
        skip = {l['digest'] for l in known.get('layers', []) if not l['needed']}
        layers = [(i, reg.blob(cache, l['digest'], l['size'], f'{arch} layer {l["digest"][7:19]} '
                                                                 f'({l["size"] / 1e6:.0f} MB)'))
                  for i, l in enumerate(man['layers']) if l['digest'] not in skip]
        local, sync = read_pacman([p for _i, p in layers])
        wanted, owner = set(), {}
        for name, required, needed_for, *needed_files in WII_PACKAGES:
            if name not in local:
                raise SystemExit(f'{repo}:{a.relock} ({arch}) has no {name}')
            version, files = local[name]
            for f in files:
                wanted.add(f)
                owner[f] = name
            repo_name, desc = sync.get(name, (None, None))
            entry = packages.setdefault(name, {'name': name, 'required': required, 'needed_for': needed_for,
                                               'versions': {}, 'archives': {}})
            entry['versions'][arch] = version  # (a host program's build can differ between x86_64 and aarch64)
            if needed_files:
                entry['files_needed'] = needed_files[0]
            if desc and desc['VERSION'][0] == version:
                fn = desc['FILENAME'][0]
                key = 'any' if fn.endswith('-any.pkg.tar.zst') else arch
                entry['archives'][key] = {'filename': fn, 'sha256': desc['SHA256SUM'][0], 'size': int(desc['CSIZE'][0]),
                                          'url': PKG_SERVER[repo_name].format(f=fn, arch=arch)}
        meta = local.get('devkitPPC')
        if meta:
            versions['devkitPPC'] = meta[0]
        hashes = hash_layers(layers, wanted)
        lost = sorted(wanted - set(hashes))
        if lost:
            raise SystemExit(f'{arch}: {len(lost)} packaged files not found in the layers, e.g. {lost[:5]}')
        used = {i for _d, _m, i in hashes.values()}
        rel = f'wii/toolchain/devkitpro.{arch}.files'
        lines = [f'# devkitPro files of the Wii build, from {repo}:{a.relock}@{index_digest} ({arch}); '
                 'written by wii/tools/setup_toolchain.py --relock',
                 '# sha256 (or @symlink target)\tmode\tpackage\tpath under the devkitPro root']
        for path in sorted(hashes):
            dg, mode, _i = hashes[path]
            lines.append(f'{dg}\t{mode:04o}\t{owner[path]}\t{path}')
        (ROOT / rel).write_text('\n'.join(lines) + '\n')
        plats[arch] = {'manifest_digest': m['digest'], 'config_digest': man['config']['digest'],
                       'layers': [{'digest': l['digest'], 'size': l['size'], 'needed': i in used}
                                  for i, l in enumerate(man['layers'])],
                       'files': rel, 'files_sha256': wii_lock.sha256_file(ROOT / rel), 'file_count': len(hashes)}
        log(f'{arch}: {len(hashes)} files in {len(WII_PACKAGES)} packages, from layer(s) '
            f'{", ".join(str(i + 1) for i in sorted(used))} of {len(man["layers"])}')
    if not plats:
        raise SystemExit(f'{repo}:{a.relock}: no linux/amd64 or linux/arm64 image')
    pk = [packages[n] for n, *_rest in WII_PACKAGES]
    pv = {p['name']: next(iter(p['versions'].values())) for p in pk}
    versions.update({'gcc': pv['devkitppc-gcc'].rsplit('-', 1)[0], 'libogc': pv['libogc'].rsplit('-', 1)[0]})
    dk = lock['devkitpro']
    dk['image'] = {'repository': repo, 'tag': a.relock, 'index_digest': index_digest}
    dk['release'] = f'devkitPPC {versions.get("devkitPPC", "?")}, GCC {versions["gcc"]}, libogc {versions["libogc"]}'
    dk['versions'] = versions
    dk['platforms'] = plats
    dk['packages'] = pk
    out = Path(a.lock)
    tmp = out.with_suffix('.tmp')
    tmp.write_text(json.dumps(lock, indent=2) + '\n')
    tmp.replace(out)
    log(f'wrote {out}: {dk["release"]}. Build and test a release with it before committing a new compiler')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument('--prefix', default=str(wii_lock.DEFAULT_PREFIX), help='where devkitPro goes (default %(default)s)')
    ap.add_argument('--packages', metavar='DIR', help="install from devkitPro's .pkg.tar.zst archives in DIR")
    ap.add_argument('--cache', help='download cache (default $XDG_CACHE_HOME/nookery-toolchain)')
    ap.add_argument('--force', action='store_true', help='replace a --prefix this script did not make')
    ap.add_argument('--reinstall', action='store_true', help='install again even when the install matches')
    ap.add_argument('--relock', metavar='TAG', help='rewrite the lock from devkitpro/devkitppc:TAG')
    ap.add_argument('--lock', default=str(wii_lock.LOCK), help=argparse.SUPPRESS)
    a = ap.parse_args()
    lock = wii_lock.load(a.lock)
    if a.relock:
        return relock(a, lock)
    prefix = install_devkitpro(a, lock)
    print_env(prefix)
    log('\nThen: python3 wii/tools/toolchain_check.py, and cmake --preset wii')


if __name__ == '__main__':
    main()
