#!/usr/bin/env python3
"""Collects everything that turns a player's own disc into the game, on the headset.

usage: make_kit.py <project folder> <ARM64 build folder> <new kit folder> [version]

The kit has no game code: the compiler, our tools, the headers the translated code
needs, and the finished parts of the program that do not come from the game.
"""
import json
import os
import re
import shlex
import shutil
import subprocess
import sys


def run(*command, **more):
    return subprocess.run(command, check=True, stdout=subprocess.PIPE, universal_newlines=True, **more).stdout


def main():
    root, build, kit = (os.path.realpath(p) for p in sys.argv[1:4])
    recomp = os.path.join(root, 'third_party', 'ps2-native-recomp')
    sdk = os.path.join(root, 'third_party', 'steamrt-arm64')
    clang = os.path.join(root, 'third_party', 'arm64-clang')
    os.makedirs(kit)

    def put(source, target):
        target = os.path.join(kit, target)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        shutil.copy2(source, target)

    for part in ('bin', 'lib', 'resource'):
        shutil.copytree(os.path.join(clang, part), os.path.join(kit, 'clang', part))
    for tool in ('eerecomp', 'vurecomp'):
        put(os.path.join(build, tool), 'bin/' + tool)
    for script in ('prepare_overlays.py', 'apply_hooks.py'):
        put(os.path.join(root, 'scripts', script), 'scripts/' + script)
    put(os.path.join(recomp, 'scripts', 'disc.py'), 'scripts/disc.py')
    put(os.path.join(root, 'installer', 'build_game.py'), 'setup/build_game.py')

    # what stays on the headset next to the game
    for name in ('play.sh', 'libraries.sh', 'steam_library.py', 'settings.txt'):
        put(os.path.join(root, 'installer', name), 'game/' + name)
    put(os.path.join(clang, 'shaderc', 'libshaderc.so.1'), 'game/lib/libshaderc.so.1')
    # SDL and all it needs, for a system that lacks some of it (libraries.sh)
    todo, seen = ['libSDL2-2.0.so.0', 'libSDL3.so.0'], set()
    while todo:
        name = todo.pop()
        if name in seen or re.match(r'(ld-linux|lib(c|m|dl|rt|pthread|gcc_s|stdc\+\+|resolv)\.so)', name):
            continue
        seen.add(name)
        source = next(p for p in (os.path.join(sdk, d, name) for d in ('usr/lib/aarch64-linux-gnu', 'lib/aarch64-linux-gnu', 'usr/lib/aarch64-linux-gnu/pulseaudio'))
                      if os.path.exists(p))
        put(source, 'game/lib/' + name)
        todo += re.findall(r'NEEDED.*\[(.+)\]', subprocess.run(['readelf', '-d', source], check=True, capture_output=True, text=True).stdout)
    with open(os.path.join(kit, 'game', 'version.txt'), 'w') as f:
        f.write((sys.argv[4] if len(sys.argv) > 4 else 'test') + '\n')

    # where a file of this computer lies in the kit
    def place(path):
        path = os.path.normpath(path)
        for start, name in ((sdk, 'sysroot'), (os.path.join(root, 'src'), 'src'),
                            (os.path.join(recomp, 'runtime', 'include'), 'include')):
            if path.startswith(start + os.sep):
                return name + path[len(start):]
        return None

    # every header that the translated code reads
    deps = run('ninja', '-C', build, '-t', 'deps')
    headers, wanted = set(), False
    for line in deps.split('\n'):
        if line and not line.startswith(' '):
            wanted = line.startswith('CMakeFiles/ps2game.dir/')
        elif wanted and line.strip():
            headers.add(line.strip())
    for path in sorted(headers):
        path = os.path.normpath(os.path.join(build, path))
        if '/lib/clang/' in path or path.startswith(os.path.join(recomp, 'generated') + os.sep):
            continue  # the compiler brings its own; the translated code is made on the headset
        if place(path) is None:
            sys.exit('a header from an unexpected place: ' + path)
        put(path, place(path))

    # how the program is linked: ask the compiler, then point it at the kit
    commands = run('ninja', '-C', build, '-t', 'commands', 'ps2run').strip().split('\n')
    link = commands[-1]
    link = link[link.index('&& ') + 3:link.rindex(' && :')]
    shown = subprocess.run(shlex.split(link) + ['-###'], cwd=build, stderr=subprocess.PIPE, universal_newlines=True, check=True).stderr
    words = shlex.split([l for l in shown.split('\n') if 'ld.lld' in l][-1])[1:]
    arguments, skip = [], False
    for word in words:
        path = os.path.normpath(os.path.join(build, word))
        if skip:
            skip = False
        elif word in ('-o',):
            skip = True
        elif word.startswith('--sysroot='):
            arguments.append('--sysroot=@KIT@/sysroot')
        elif word.startswith('-L'):
            folder = os.path.normpath(os.path.join(build, word[2:]))
            if place(folder) and '-L@KIT@/' + place(folder) not in arguments:
                arguments.append('-L@KIT@/' + place(folder))
        elif os.path.basename(word) == 'libps2game.a':
            arguments.append('@GAME@')
        elif not word.startswith('-') and os.path.isfile(path):
            target = place(path) or 'lib/' + os.path.basename(path)
            if place(path) is None and os.path.exists(os.path.join(kit, target)) and '@KIT@/' + target not in arguments:
                sys.exit('two files called ' + target)
            put(path, target)
            arguments.append('@KIT@/' + target)
        else:
            arguments.append(word)
    # the libraries that are named, not given as files; -l finds them in the sysroot
    for name in ('libc.so', 'libc.so.6', 'libc_nonshared.a', 'libm.so', 'libm.so.6', 'libmvec.so.1', 'libdl.so', 'libdl.so.2', 'libdl.a',
                 'libpthread.so', 'libpthread.so.0', 'libpthread.a', 'librt.so', 'librt.so.1', 'librt.a', 'ld-linux-aarch64.so.1',
                 'libgcc_s.so', 'libgcc_s.so.1', 'libgcc.a', 'libgcc_eh.a', 'libstdc++.a', 'crtbegin.o'):
        for folder in ('lib/aarch64-linux-gnu', 'usr/lib/aarch64-linux-gnu', 'lib', 'usr/lib/gcc-14/lib/gcc/aarch64-linux-gnu/14',
                       'usr/lib/gcc-14/lib/gcc/aarch64-linux-gnu/lib64'):
            path = os.path.join(sdk, folder, name)
            if os.path.isfile(path):
                put(path, 'sysroot/' + folder + '/' + name)
    # a program that prepares small vector programs, made here because the headset has nothing to run its build with
    flags = [w for w in shlex.split(link) if w.startswith(('--target', '--sysroot', '-march', '-ffp', '--gcc-install', '-fuse-ld', '-static-lib'))]
    subprocess.run(['clang++', *flags, '-std=c++20', '-O1', '-I', os.path.join(recomp, 'runtime', 'include'),
                    '-o', os.path.join(kit, 'bin', 'vu0_programs'), os.path.join(root, 'tools', 'vu0_programs.cpp')], check=True)

    subprocess.run(['clang++', *flags, '-std=c++20', '-O2', '-I', os.path.join(root, 'third_party', 'stb'),
                    '-o', os.path.join(kit, 'bin', 'pictures'), os.path.join(root, 'installer', 'pictures.cpp')], check=True)

    # the compiler's options, as in the build here
    ninja = [c for c in run('ninja', '-C', build, '-t', 'commands', 'libps2game.a').split('\n') if c.endswith('/table.cpp')][0]
    options = [w for w in shlex.split(ninja) if w.startswith(('-march', '-ffp', '-O', '-D', '-std', '-Wno'))]
    with open(os.path.join(kit, 'kit.json'), 'w') as f:
        json.dump({'compile': options, 'link': arguments}, f, indent=1)
    for tool in ('eerecomp', 'vurecomp', 'vu0_programs', 'pictures'):
        subprocess.run(['aarch64-linux-gnu-strip', os.path.join(kit, 'bin', tool)], check=True)


main()
