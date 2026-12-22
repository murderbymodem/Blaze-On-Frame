#!/usr/bin/env python3
"""Makes the source package that belongs to an AppImage. Publish both together.

usage: collect_sources.py <project folder> <version> <new .tar file>

It holds the complete source of what the GPL and the LGPL ask it for: this project,
the recompiler with PCSX2's renderer as changed here, and the exact source packages of
the bundled libraries under such licenses. The commit must be the one the AppImage was made from.
"""
import concurrent.futures
import gzip
import hashlib
import io
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

VALVE = 'https://repo.steampowered.com/steamrt3c/images/%s/'
INDEX = 'com.valvesoftware.SteamRuntime.Sdk-arm64-steamrt3c'
# source packages under the GPL, the LGPL or partly so, of files that come from Valve's SDK
LIBRARIES = {'alsa-lib', 'dbus', 'flac', 'fribidi', 'gcc-10', 'gcc-14', 'glibc', 'libasyncns', 'libgcrypt20', 'libgpg-error', 'libsndfile',
             'libdecor-0', 'libsdl3', 'lz4', 'pulseaudio', 'systemd', 'xz-utils', 'libzstd'}
UBUNTU = 'http://archive.ubuntu.com/ubuntu/pool/'
# the .dsc files name everything else with its checksum
UBUNTU_PACKAGES = (('main/g/glibc/', 'glibc_2.39-0ubuntu8.dsc', 'af44b50b4aba75916f920337523d89698c465fafb720268bb87b2555000bea7a'),
                   ('main/g/gcc-14/', 'gcc-14_14-20240412-0ubuntu1.dsc', 'f7a090321150c62c21ebd2bec9ba5c2f680ad97ab2b0cc4e4099533eff65a743'),
                   ('main/libz/libzstd/', 'libzstd_1.5.5+dfsg2-2build1.dsc', '330bdd9c79c9bb2b2f10fb76f9e80e5975d5cea6b37c7272f69261b2d14289b6'),
                   ('main/x/xz-utils/', 'xz-utils_5.6.1+really5.4.5-1.dsc', '7d7ab95b2004b949a083b66190ad8dc8272fae32e04888027a2a40976844207c'))
RUNTIME = (('https://github.com/AppImage/type2-runtime/archive/fedfad51acc2860b2916a1eef32ba4a500ff31ef.tar.gz', 'type2-runtime-fedfad5.tar.gz', None),
           ('https://github.com/libfuse/libfuse/releases/download/fuse-3.15.0/fuse-3.15.0.tar.xz', 'fuse-3.15.0.tar.xz',
            '70589cfd5e1cff7ccd6ac91c86c01be340b227285c5e200baa284e401eea2ca0'),
           ('https://github.com/vasi/squashfuse/archive/0.5.2.tar.gz', 'squashfuse-0.5.2.tar.gz',
            'db0238c5981dabbd80ee09ae15387f390091668ca060a7bc38047912491443d3'))
README = '''Source of Blaze on Frame, version @VERSION@
================================================

This belongs to BlazeOnFrame-aarch64.AppImage of the same version. It has no
file of the game.

blaze-on-frame/                this project
blaze-on-frame/third_party/    ps2-native-recomp with PCSX2's renderer, with our patches applied
                                    (CHANGES-BLAZE-ON-FRAME.txt there lists them), OpenXR's loader, stb
appimage-runtime/                   the small program at the start of the AppImage
libraries/valve/                    libraries from Valve's Steam Runtime @SDK@
libraries/ubuntu/                   what the bundled compiler needs, from Ubuntu 24.04

To build the AppImage, on Ubuntu or Debian for x86-64 and with your own disc image:

  cd blaze-on-frame
  ./scripts/build_game.sh "/path/to/your disc.iso"
  ./scripts/build_arm64.sh
  ./scripts/build_appimage.sh

The scripts download the ready-made parts (Valve's SDK, Clang, wgpu-native), check
them, and say what else is missing. Each package in libraries/ is built the way
Debian does it: dpkg-source -x <name>.dsc, then dpkg-buildpackage.

Not in here, because their licenses do not ask for it, are the sources of the parts
under permissive licenses. They are at:
  Clang, LLVM, lld 18.1.3   http://archive.ubuntu.com/ubuntu/pool/main/l/llvm-toolchain-18/
  wgpu-native v29.0.1.1     https://github.com/gfx-rs/wgpu-native
  the SDK's other packages  https://repo.steampowered.com/steamrt3c/images/@SDK@/sources/
'''


def sha256(path):
    value = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            value.update(block)
    return value.hexdigest()


def main():
    root, version, out = os.path.realpath(sys.argv[1]), sys.argv[2], os.path.realpath(sys.argv[3])
    third = os.path.join(root, 'third_party')
    recomp = os.path.join(third, 'ps2-native-recomp')
    store = os.path.join(third, 'sources')
    os.makedirs(store, exist_ok=True)
    with open(os.path.join(third, 'steamrt-arm64', '.version')) as f:
        sdk = f.read().strip()

    def fetch(address, name, wanted):
        path = os.path.join(store, name)
        if not os.path.exists(path):
            subprocess.run(['curl', '-sSfL', '--retry', '4', '-A', 'blaze-on-frame-build', '-o', path + '.part', address], check=True)
            os.replace(path + '.part', path)
        if wanted and sha256(path) != wanted:
            sys.exit('%s is not the expected file: %s' % (address, sha256(path)))
        return path

    def git(folder, *words, **more):
        return subprocess.run(['git', '-C', folder, *words], check=True, stdout=subprocess.PIPE, **more).stdout

    def checksums(control):
        block = re.search(r'^Checksums-Sha256:\s*\n((?: .*\n?)+)', control, re.M).group(1)
        return [(l.split()[2], l.split()[0]) for l in block.strip().split('\n')]

    if git(root, 'status', '--porcelain').strip():
        sys.exit('commit first: the source package must be the same as what was built')

    # the libraries: (place in the package, address, name, checksum)
    wanted = [('appimage-runtime/' + n, a, n, s) for a, n, s in RUNTIME]
    base = VALVE % sdk
    index = fetch(base + INDEX + '-sources.deb822.gz', 'valve-%s-sources.gz' % sdk, None)
    manifest = fetch(base + INDEX + '.manifest.deb822.gz', 'valve-%s-manifest.gz' % sdk, None)
    used = {}
    for block in gzip.open(manifest, 'rt', errors='replace').read().split('\n\n'):
        fields = dict(l.split(': ', 1) for l in block.split('\n') if re.match(r'[A-Z][\w-]*: ', l))
        if 'Package' in fields:
            found = re.match(r'(\S+)(?: \((.+)\))?', fields.get('Source', fields['Package']))
            if found.group(1) in LIBRARIES:
                # "+bsrt3c.1" only says that Valve built the same source again
                used.setdefault(found.group(1), set()).add(re.sub(r'\+bsrt3c\.\d+$', '', found.group(2) or fields['Version']))
    missing = {(p, v) for p in LIBRARIES for v in used.get(p, {'not in the SDK'})}
    for block in gzip.open(index, 'rt', errors='replace').read().split('\n\n'):
        name, number = (re.search(r'^%s: (.+)$' % k, block, re.M) for k in ('Package', 'Version'))
        if name and number and (name.group(1), number.group(1)) in missing:
            missing.discard((name.group(1), number.group(1)))
            wanted += [('libraries/valve/' + f, base + 'sources/' + f, f, s) for f, s in checksums(block + '\n')]
    if missing:
        sys.exit('no source found for: %s' % sorted(missing))
    for folder, dsc, check in UBUNTU_PACKAGES:
        with open(fetch(UBUNTU + folder + dsc, dsc, check), encoding='utf-8', errors='replace') as f:
            wanted += [('libraries/ubuntu/' + n, UBUNTU + folder + n, n, s) for n, s in checksums(f.read())]
        wanted.append(('libraries/ubuntu/' + dsc, UBUNTU + folder + dsc, dsc, check))
    names = {}
    for _, _, name, check in wanted:
        if names.setdefault(name, check) != check:
            sys.exit('two different files called ' + name)
    unique = {name: (address, name, check) for _, address, name, check in wanted}
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        list(pool.map(lambda w: fetch(*w), unique.values()))

    with tempfile.TemporaryDirectory(dir=os.path.dirname(out)) as work:
        ours = os.path.join(work, 'blaze-on-frame')
        os.mkdir(ours)

        def export(folder, target):
            os.makedirs(target, exist_ok=True)
            with tarfile.open(fileobj=io.BytesIO(git(folder, 'archive', '--format=tar', 'HEAD'))) as tar:
                tar.extractall(target, filter='data')

        export(root, ours)
        copy = os.path.join(ours, 'third_party', 'ps2-native-recomp')
        export(recomp, copy)
        for patch in sorted(os.listdir(os.path.join(root, 'patches'))):
            subprocess.run(['patch', '-p1', '--quiet', '--no-backup-if-mismatch', '-i', os.path.join(root, 'patches', patch)], cwd=copy, check=True)
        with open(os.path.join(copy, '.changed-copy'), 'wb') as f:
            f.write(git(recomp, 'rev-parse', 'HEAD'))
        # what was built must be this, file by file
        for line in git(recomp, 'status', '--porcelain', '-uall', text=True).splitlines():
            name = line[3:]
            with open(os.path.join(recomp, name), 'rb') as a, open(os.path.join(copy, name), 'rb') as b:
                if a.read() != b.read():
                    sys.exit('third_party/ps2-native-recomp/%s is not what patches/ makes' % name)
        export(os.path.join(third, 'openxr-sdk'), os.path.join(ours, 'third_party', 'openxr-sdk'))
        with open(os.path.join(ours, 'third_party', 'openxr-sdk', '.changed-copy'), 'wb') as f:
            f.write(git(os.path.join(third, 'openxr-sdk'), 'rev-parse', 'HEAD'))
        shutil.copytree(os.path.join(third, 'stb'), os.path.join(ours, 'third_party', 'stb'))
        for base_folder, _, files in os.walk(ours):
            for name in files:
                if re.search(r'\.(iso|cue|chd|state|ps2|irx|elf)$|^s[lcu][a-z]{2}_\d', name, re.I):
                    sys.exit('this looks like a file of a game: ' + os.path.join(base_folder, name))
        with open(os.path.join(work, 'README.txt'), 'w') as f:
            f.write(README.replace('@VERSION@', version).replace('@SDK@', sdk))

        top = 'BlazeOnFrame-source-' + version

        def clean(entry):
            entry.uid = entry.gid = 0
            entry.uname = entry.gname = 'root'
            return entry

        with tarfile.open(out + '.part', 'w') as tar:
            tar.add(os.path.join(work, 'README.txt'), top + '/README.txt', filter=clean)
            tar.add(ours, top + '/blaze-on-frame', filter=clean)
            for place in sorted({(p, n) for p, _, n, _ in wanted}):
                tar.add(os.path.join(store, place[1]), top + '/' + place[0], filter=clean)
        os.replace(out + '.part', out)
    print('%s: %d MB' % (out, os.path.getsize(out) // 1000000))


main()
