#!/usr/bin/env python3
"""Puts the license text of every part of the AppImage into one folder.

usage: collect_licenses.py <project folder> <new folder>

Texts that come with no package here are downloaded once into third_party/licenses,
from the exact versions that go into the AppImage, and checked.
"""
import concurrent.futures
import hashlib
import io
import os
import re
import shutil
import subprocess
import sys
import tarfile

GITHUB = 'https://raw.githubusercontent.com/'
WGPU = 'v29.0.1.1'
WGPU_LOCK = '9f780c3e7e792c19ae22e708cf899eb177b5696c9ab61215c6ae235adcecbdb0'
# what is linked into the small program at the start of every AppImage
# (https://github.com/AppImage/type2-runtime, commit fedfad5; the binary names it)
RUNTIME = (
    ('type2-runtime', 'AppImage/type2-runtime/fedfad5/LICENSE', 'aa154fc9070614bbe7921f89db11efd1dba7a1f3a41685958110e2230f9c0ca1'),
    ('libfuse 3.15.0 (the library: LGPL 2.1)', 'libfuse/libfuse/fuse-3.15.0/LICENSE', 'b8832d9caaa075bbbd2aef24efa09f8b7ab66a832812d88c602da0c7b4397fad'),
    ('libfuse 3.15.0, LGPL 2.1', 'libfuse/libfuse/fuse-3.15.0/LGPL2.txt', 'dc626520dcd53a22f727af3ee42c770e56c97a64fe3adb063799d8ab032fe551'),
    ('squashfuse 0.5.2', 'vasi/squashfuse/0.5.2/LICENSE', '9e909cc8a8ba27b1a649c964cf9eda37de911f3138c2b64e6d2f01703904ac13'),
    ('musl', 'kraj/musl/v1.2.5/COPYRIGHT', 'f9bc4423732350eb0b3f7ed7e91d530298476f8fec0c6c427a1c04ade22655af'),
    ('zstd', 'facebook/zstd/v1.5.6/LICENSE', '7055266497633c9025b777c78eb7235af13922117480ed5c674677adc381c9d8'),
    ('mimalloc', 'microsoft/mimalloc/v2.1.7/LICENSE', '19c99805e7a44a34b297a75d1edea9985e300066dfc024d5c99d4236d4573b5d'),
    ('zlib', 'madler/zlib/v1.3.1/LICENSE', '845efc77857d485d91fb3e0b884aaa929368c717ae8186b66fe1ed2495753243'),
)
RUST = ('rust-lang/rust/01f6ddf7588f42ae2d7eb0a2f21d44e8e96674cf/', (('COPYRIGHT', '172020dbfd5b53a226dfde77616190a48dcff519b0bc0e6deb91a8450782c4af'), ('LICENSE-MIT', 'b71bd43a069ca0641a9ecfe585ca7b3c53b5cc1608f8b68321168698e28b5ea1')))
WGPU_OWN = (('LICENSE.MIT', 'c7fea58d1cfe49634cd92e54fc10a9d871f4b275321a4cd8c09e449122caaeb4'), ('LICENSE.APACHE', 'a6cba85bc92e0cff7a450b1d873c0eaa2e9fc96bf472df0247a26bec77bf3ff9'))
# Debian packages from Valve's SDK whose files are in the AppImage
PACKAGES = '''libsdl2-2.0-0 libsdl3-0 libpng16-16 zlib1g gcc-14-base gcc-10-base libc6 libc6-dev linux-libc-dev libflac8 libx11-6 libx11-xcb1
libxau6 libxcursor1 libxdmcp6 libxext6 libxfixes3 libxi6 libxrandr2 libxrender1 libxss1 libxtst6 libasound2 libasyncns0 libbsd0 libdbus-1-3
libdecor-0-0 libffi7 libfribidi0 libgcrypt20 libgpg-error0 liblz4-1 liblzma5 libmd0 libogg0 libopus0 libpulse0 libsndfile1 libsystemd0
libvorbis0a libvorbisenc2 libwayland-client0 libwayland-cursor0 libwayland-egl1 libxcb1 libxkbcommon0 libzstd1'''.split()
LICENSE_FILE = re.compile(r'(licen[cs]e|copying|copyright|notice|unlicense)', re.I)


def main():
    root, target = (os.path.realpath(p) for p in sys.argv[1:3])
    third = os.path.join(root, 'third_party')
    recomp = os.path.join(third, 'ps2-native-recomp')
    store = os.path.join(third, 'licenses')
    os.makedirs(store, exist_ok=True)
    os.makedirs(target)

    def fetch(address, wanted):
        path = os.path.join(store, re.sub(r'[^\w.-]+', '_', address.split('://')[1]))
        if not os.path.exists(path):
            subprocess.run(['curl', '-sSfL', '--retry', '4', '-A', 'blaze-on-frame-build', '-o', path + '.part', address], check=True)
            os.replace(path + '.part', path)
        with open(path, 'rb') as f:
            data = f.read()
        if hashlib.sha256(data).hexdigest() != wanted:
            sys.exit('%s is not the expected file: %s' % (address, hashlib.sha256(data).hexdigest()))
        return data

    def text(*parts):
        with open(os.path.join(*parts), encoding='utf-8', errors='replace') as f:
            return f.read()

    def put(name, content):
        with open(os.path.join(target, name), 'w', encoding='utf-8') as f:
            f.write(content.replace('\r\n', '\n').strip() + '\n')

    def together(pieces):
        """(title, text) pairs; a text that several have is there once."""
        same = {}
        for title, content in pieces:
            same.setdefault(content.replace('\r\n', '\n').strip(), []).append(title)
        line = '=' * 78
        return '\n\n'.join('%s\n%s\n%s\n\n%s' % (line, '\n'.join(titles), line, content) for content, titles in same.items())

    put('GPL-3.0.txt', text(root, 'LICENSE'))
    put('NOTICE.txt', text(root, 'NOTICE.txt'))
    put('changes-to-ps2-native-recomp-and-pcsx2.txt', text(recomp, 'CHANGES-BLAZE-ON-FRAME.txt'))

    gs = os.path.join(recomp, 'pcsx2-gs')
    parts = [('ps2-native-recomp: NOTICE.txt', text(recomp, 'NOTICE.txt')),
             ('ps2-native-recomp and ps2-web-recomp: LICENSE-MIT.txt, for the versions before the GPL', text(recomp, 'LICENSE-MIT.txt')),
             ('Play! (tables of the film decoder)', text(recomp, 'runtime', 'src', 'ipu', 'NOTICE')),
             ('PCSX2, the graphics part: where it comes from', text(gs, 'VERSION.txt')),
             ('PCSX2, the graphics part: changes by ps2-native-recomp', text(gs, 'CHANGES.txt')),
             ('fmt', text(gs, '3rdparty', 'fmt', 'LICENSE')),
             ('fast_float', text(gs, '3rdparty', 'fast_float', 'LICENSE-MIT')),
             ('Vulkan headers', text(gs, '3rdparty', 'vulkan', 'LICENSE.txt')),
             ('shaderc headers', text(gs, 'shaderc', 'LICENSE'))]
    # libraries that are a single header have their license at its start or end
    for name, wanted in (('xxhash.h', 'BSD 2-Clause'), ('vk_mem_alloc.h', 'Permission is hereby granted')):
        found = [os.path.join(b, name) for b, _, files in os.walk(os.path.join(gs, '3rdparty')) if name in files]
        comment = [c for c in re.findall(r'/\*.*?\*/|(?:^//[^\n]*\n)+', text(found[0]), re.S | re.M) if wanted in c] if found else []
        if not comment:
            sys.exit('no license found in ' + name)
        parts.append((name, comment[0]))
    put('ps2-native-recomp-and-pcsx2.txt', together(parts))

    put('openxr-sdk.txt', text(third, 'openxr-sdk', 'LICENSE'))
    put('saira-font.txt', text(third, 'appimage', 'OFL.txt'))
    stb = text(third, 'stb', 'stb_image.h')
    put('stb.txt', 'stb_image, stb_image_write, stb_image_resize\n\n' + stb[stb.rindex('This software is available under 2 licenses'):].replace('*/', ''))
    shutil.copytree(os.path.join(third, 'arm64-clang', 'licenses'), os.path.join(target, 'compiler'))
    os.mkdir(os.path.join(target, 'libraries'))
    for name in PACKAGES:
        put('libraries/%s.txt' % name, text(third, 'steamrt-arm64', 'usr', 'share', 'doc', name, 'copyright'))

    # the texts that Debian's notices only point to
    common = '/usr/share/common-licenses'
    wanted = set()
    for base, _, names in os.walk(target):
        for name in names:
            wanted.update(re.findall(r'common-licenses/([A-Za-z0-9]+(?:-[0-9]+(?:\.[0-9]+)*)?)', text(base, name)))
    wanted = {w for w in wanted if w != 'GPL-3.0'} | {'LGPL-2.1', 'LGPL-3', 'GPL-2', 'GPL-3'}
    os.mkdir(os.path.join(target, 'common-licenses'))
    for name in sorted(wanted):
        if not os.path.exists(os.path.join(common, name)):
            sys.exit('%s/%s is missing on this computer (it comes with Debian and Ubuntu)' % (common, name))
        put('common-licenses/%s.txt' % name, text(common, name))

    put('appimage-runtime.txt', together([(title, fetch(GITHUB + path, wanted).decode()) for title, path, wanted in RUNTIME]))

    # wgpu-native, and every Rust package that its list of versions names
    base = GITHUB + 'gfx-rs/wgpu-native/%s/' % WGPU
    lock = fetch(base + 'Cargo.lock', WGPU_LOCK).decode()
    crates = re.findall(r'\[\[package\]\]\nname = "([^"]+)"\nversion = "([^"]+)"\nsource = "registry[^"]*"\nchecksum = "([0-9a-f]{64})"', lock)

    def crate(what):
        name, version, wanted = what
        data = fetch('https://static.crates.io/crates/%s/%s-%s.crate' % (name, name, version), wanted)
        texts, kind = [], 'not stated'
        with tarfile.open(fileobj=io.BytesIO(data), mode='r:gz') as tar:
            for member in tar:
                short = member.name.split('/', 1)[-1]
                if member.isfile() and short == 'Cargo.toml':
                    found = re.search(r'^license\s*=\s*"([^"]+)"', tar.extractfile(member).read().decode(), re.M)
                    kind = found.group(1) if found else kind
                elif member.isfile() and LICENSE_FILE.search(os.path.basename(short)) and not short.endswith('.rs'):
                    texts.append(tar.extractfile(member).read().decode(errors='replace'))
        return name, version, kind, texts

    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        done = list(pool.map(crate, crates))
    bad = [c[0] for c in done if re.search(r'GPL|not stated', c[2]) and ' OR ' not in c[2]]
    if bad:
        sys.exit('look at the license of: ' + ', '.join(bad))
    rust = [('Rust standard library: ' + n, fetch(GITHUB + RUST[0] + n, w).decode()) for n, w in RUST[1]]
    pieces = [('wgpu-native %s: %s' % (WGPU, n), fetch(base + n, w).decode()) for n, w in WGPU_OWN] + rust
    listed = ['wgpu-native and the Rust packages in it. Some of these are only used on other systems.', '']
    for name, version, kind, texts in done:
        listed.append('%s %s: %s%s' % (name, version, kind, '' if texts else '; its package has no text of its own, see the common texts here'))
        pieces += [('%s %s' % (name, version), t) for t in texts]
    put('wgpu-native-and-rust-packages.txt', '\n'.join(listed) + '\n\n' + together(pieces))
    print('licenses: %d files, %d Rust packages' % (sum(len(n) for _, _, n in os.walk(target)), len(done)))


main()
