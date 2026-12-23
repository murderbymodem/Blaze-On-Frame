#!/usr/bin/env python3
"""Makes the game from the player's own disc image, on the headset.

usage: build_game.py check <disc image>
       build_game.py make <kit> <disc image> <folder of the game> [texture pack .zip | download]
       build_game.py pictures <kit> <folder of the game>

Prints lines for the window that started it: "@progress <0 to 1> <text>",
"@error <text>" and at the end "@done".
"""
import base64
import concurrent.futures
import glob
import hashlib
import html
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
import urllib.request
import zipfile

SCRIPTS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'scripts')
PROGRAM = 'SLUS_200.80'
SHA1 = '516add5b61a7f86199a5db9f920633267e9fbc36'
OVERLAYS = ['GRIFFON.BIN', 'TITLE.BIN', 'DATABASE.BIN', 'MCCHECK.BIN', 'OPEN.BIN']
# "Gungriffon Blaze (SLUS-20080) HD Texture Pack" by callofcthuloo, from their own link in
# https://gbatemp.net/threads/gungriffon-blaze-slus-20080-hd-texture-pack-upscale.668367/
PACK = ('https://www.mediafire.com/file/gfn5dzbt5ev3p5e/', 1941611471, 'ec0e3cea46db9971c3c8aca2ab6081845717236bc7ceacaff1a1f225efae8795')
# the original cover for the Steam library: a scan of the sleeve, and the logo cut out
COVER = ('https://archive.org/download/GungriffonBlazeManual/Gungriffon%20Blaze%20-%20Cover.jpg', 9630484,
         '979eef918e41e8bfefe62c795ce1334ccb1aa49c3f0ec3c9de287d165d44479d')
LOGO = ('https://raw.githubusercontent.com/libretro-thumbnails/Sony_-_PlayStation_2/master/Named_Logos/Gungriffon%20Blaze%20%28USA%29.png', 62954,
        'b940aec3bcbd2ae9d699d58b76f0c2d9bbc989f1831e8b8846b16ebce605d0cb')
PACK_FOLDER = 'SLUS-20080/replacements/'
SPACE = 1500 << 20


class Problem(Exception):
    """Something the player should read."""


def progress(part, text):
    print('@progress %.4f %s' % (part, text), flush=True)


def tool(command, what, **more):
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True, errors='replace', **more)
    if done.returncode:
        print(' '.join(command)[:2000], file=sys.stderr)
        print(done.stdout[-6000:], file=sys.stderr, flush=True)
        raise Problem('%s did not work (error %d). The log has the details.' % (what, done.returncode))
    return done.stdout


def disc(*arguments):
    """The recompiler's disc reader; its last words when it cannot read the file."""
    done = subprocess.run([sys.executable, '-I', os.path.join(SCRIPTS, 'disc.py'), *arguments],
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True, errors='replace')
    if done.returncode:
        words = done.stderr.strip().split('\n')[-1]
        print(done.stderr, file=sys.stderr, flush=True)
        raise Problem('This file could not be read as a disc image: ' + words)


def sha1(path):
    value = hashlib.sha1()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            value.update(block)
    return value.hexdigest()


def check(image, folder):
    """The game's program file, taken out of the disc image into `folder`."""
    if not os.path.isfile(image):
        raise Problem('That file is not there any more.')
    disc('extract', image, folder, PROGRAM)
    path = os.path.join(folder, PROGRAM)
    if not os.path.isfile(path):
        raise Problem('This is not the USA release of Gungriffon Blaze (SLUS-20080). Other releases do not work.')
    if sha1(path) != SHA1:
        raise Problem('The game on this disc image is not the version this was made for. The file may be damaged or patched.')
    return path


def is_raw(image):
    """A CD copied with everything around its data (2352 bytes per sector), or a .cue for one."""
    if image.lower().endswith('.cue'):
        return True
    with open(image, 'rb') as f:
        return f.read(12) == b'\0' + b'\xff' * 10 + b'\0'


def copy_disc(image, target):
    """The disc as a plain .iso in the game's own folder, so that the original can be moved."""
    if is_raw(image):
        disc('iso', image, target)
        return
    size, done = os.path.getsize(image), 0
    with open(image, 'rb') as source, open(target + '.part', 'wb') as out:
        for block in iter(lambda: source.read(8 << 20), b''):
            out.write(block)
            done += len(block)
            progress(0.01 + 0.05 * done / size, 'Copying your disc image')
    os.replace(target + '.part', target)


def open_link(address, start):
    request = urllib.request.Request(address, headers={'User-Agent': 'Mozilla/5.0 (X11; Linux aarch64)', **({'Range': 'bytes=%d-' % start} if start else {})})
    return urllib.request.urlopen(request, timeout=30)


def direct_link(page):
    """MediaFire sometimes answers with a page that has the link to the file."""
    hidden = re.search(r'data-scrambled-url="([^"]+)"', page)
    if hidden:
        return base64.b64decode(hidden.group(1)).decode()
    plain = re.search(r'href="(https://download[^"]+)"', page)
    return html.unescape(plain.group(1)) if plain else None


def download(what, target, tell):
    """Tries one address after the other; `what` has one or several."""
    addresses, size, wanted = what
    for address in (addresses,) if isinstance(addresses, str) else addresses:
        if download_from(address, size, wanted, target, tell):
            return True
        print('nothing to be had from %s' % address, file=sys.stderr, flush=True)
    return False


def download_from(address, size, wanted, target, tell):
    """Goes on where an earlier try stopped. The file is only used if it is exactly the known one."""
    part = target + '.part'
    for tries in range(6):
        have = os.path.getsize(part) if os.path.exists(part) else 0
        if have >= size:
            break
        try:
            with open_link(address, have) as answer:
                if 'text/html' in answer.headers.get('Content-Type', ''):
                    link = direct_link(answer.read(4 << 20).decode(errors='replace'))
                    if not link or link == address or not link.startswith('https://'):
                        raise OSError('the page has no link to the file')
                    address = link
                    continue
                if have and answer.status != 206:
                    have = 0  # it starts over
                with open(part, 'ab' if have else 'wb') as out:
                    for block in iter(lambda: answer.read(1 << 20), b''):
                        out.write(block)
                        have += len(block)
                        tell(min(1.0, have / size))
                        if have > size:
                            break
        except (OSError, ValueError) as error:  # urllib's errors are OSErrors
            print('download, try %d: %s' % (tries + 1, error), file=sys.stderr, flush=True)
            time.sleep(1 + 2 * tries)
    value = hashlib.sha256()
    if os.path.exists(part):
        with open(part, 'rb') as f:
            for block in iter(lambda: f.read(8 << 20), b''):
                value.update(block)
        if value.hexdigest() == wanted:
            os.replace(part, target)
            return True
        if os.path.getsize(part) >= size:
            print('the download is not the known file: %s' % value.hexdigest(), file=sys.stderr, flush=True)
            os.remove(part)
    return False


def get_pictures(kit, folder):
    """The Steam library's pictures. The game works without them."""
    art, work = os.path.join(folder, 'art'), os.path.join(folder, 'downloads')
    names = ('cover.jpg', 'wide.jpg', 'hero.jpg', 'logo.png', 'icon.png')
    if all(os.path.exists(os.path.join(art, n)) for n in names):
        return True
    os.makedirs(work, exist_ok=True)
    scan, logo, new = os.path.join(work, 'cover-scan.jpg'), os.path.join(work, 'logo.png'), os.path.join(work, 'art')
    os.makedirs(new, exist_ok=True)
    for what, target in ((COVER, scan), (LOGO, logo)):
        if not os.path.exists(target) and not download(what, target, lambda _: None):
            return False
    clang = os.path.join(kit, 'clang', 'lib')
    try:
        tool([os.path.join(clang, 'ld-linux-aarch64.so.1'), '--library-path', clang, os.path.join(kit, 'bin', 'pictures'), scan, logo, new], 'Cutting the pictures')
    except Problem:
        return False
    os.makedirs(art, exist_ok=True)
    for name in names:
        os.replace(os.path.join(new, name), os.path.join(art, name))
    for old in (scan, logo):
        os.remove(old)
    os.rmdir(new)
    return True


def unpack_textures(pack, target, start, end):
    done_mark = os.path.join(target, '.complete')
    stamp = '%d %s' % (os.path.getsize(pack), os.path.basename(pack))
    if os.path.exists(done_mark):
        with open(done_mark) as f:
            if f.read() == stamp:
                return
    part = target + '.part'
    shutil.rmtree(part, ignore_errors=True)
    try:
        with zipfile.ZipFile(pack) as archive:
            members = [m for m in archive.infolist() if not m.is_dir() and PACK_FOLDER in m.filename.replace('\\', '/')]
            if not members:
                raise Problem('This .zip is not a texture pack for this game: it has no folder %s' % PACK_FOLDER.rstrip('/'))
            size, done, told = sum(m.file_size for m in members) or 1, 0, 0
            if shutil.disk_usage(os.path.dirname(target)).free < size + (300 << 20):
                raise Problem('The texture pack needs %.1f GB of free space.' % ((size + (300 << 20)) / 1e9))
            for member in members:
                name = member.filename.replace('\\', '/')
                name = name[name.index(PACK_FOLDER):]
                path = os.path.normpath(os.path.join(part, name))
                if not path.startswith(part + os.sep):
                    raise Problem('This texture pack has a file with a strange name; it was not used.')
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with archive.open(member) as source, open(path, 'wb') as out:
                    shutil.copyfileobj(source, out, 1 << 20)
                done += member.file_size
                if done - told > size // 200:
                    told = done
                    progress(start + (end - start) * done / size, 'Unpacking the texture pack')
        with open(os.path.join(part, '.complete'), 'w') as f:
            f.write(stamp)
        shutil.rmtree(target, ignore_errors=True)
        os.replace(part, target)
    except (zipfile.BadZipFile, EOFError, OSError) as error:
        raise Problem('The texture pack could not be unpacked: %s' % error)
    finally:
        shutil.rmtree(part, ignore_errors=True)


class Compiler:
    def __init__(self, kit, work):
        self.kit, self.work = kit, work
        with open(os.path.join(kit, 'kit.json')) as f:
            self.words = json.load(f)
        clang = os.path.join(kit, 'clang')
        # with its own C library, whatever the headset has
        self.start = [os.path.join(clang, 'lib', 'ld-linux-aarch64.so.1'), '--library-path', os.path.join(clang, 'lib')]
        gcc = os.path.join(kit, 'sysroot', 'usr', 'lib', 'gcc-14', 'lib', 'gcc', 'aarch64-linux-gnu', '14')
        self.compiler = [*self.start, os.path.join(clang, 'bin', 'clang'), '--driver-mode=g++', '--target=aarch64-linux-gnu',
                         '--sysroot=' + os.path.join(kit, 'sysroot'), '-resource-dir', os.path.join(clang, 'resource'),
                         '--gcc-install-dir=' + gcc, *self.words['compile'], '-I', os.path.join(kit, 'include')]
        # objects of a run that was stopped only fit if everything they were made with is the same
        kind = hashlib.sha1(json.dumps(self.words).encode())
        for part in ('src', 'include'):
            for base, folders, names in os.walk(os.path.join(kit, part)):
                folders.sort()
                for name in sorted(names):
                    kind.update(name.encode() + bytes.fromhex(sha1(os.path.join(base, name))))
        self.kind = kind.digest()
        self.running, self.stopped, self.lock = set(), False, threading.Lock()

    def compile(self, source):
        """One file; not again if a run that was stopped has done it."""
        target = os.path.join(self.work, os.path.basename(source) + '.o')
        with open(source, 'rb') as f:
            text = f.read()
        mark = hashlib.sha1(text + self.kind).hexdigest()
        if os.path.exists(target):
            try:
                with open(target + '.mark') as f:
                    if f.read() == mark:
                        return target
            except OSError:
                pass
        with self.lock:
            if self.stopped:
                raise Problem('stopped')
            process = subprocess.Popen([*self.compiler, '-I', os.path.dirname(source), '-c', source, '-o', target],
                                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True, errors='replace')
            self.running.add(process)
        output = process.communicate()[0]
        with self.lock:
            self.running.discard(process)
        if process.returncode:
            if not self.stopped:
                print(output[-4000:], file=sys.stderr, flush=True)
            raise Problem('Compiling %s did not work (error %d).%s' % (
                os.path.basename(source), process.returncode, ' There may not be enough free memory.' if process.returncode < 0 else ''))
        with open(target + '.mark', 'w') as f:
            f.write(mark)
        return target

    def stop(self):
        with self.lock:
            self.stopped = True
            for process in self.running:
                process.terminate()

    def compile_all(self, sources, start, end):
        # the big files first, so that no single one is left for the end
        sources = sorted(sources, key=os.path.getsize, reverse=True)
        # how long a file takes; the tables are long but simple
        effort = {s: os.path.getsize(s) // (20 if 'table' in os.path.basename(s) else 1) for s in sources}
        size, done, objects = sum(effort.values()), 0, []
        jobs = max(1, min(len(os.sched_getaffinity(0)), memory() // (700 << 20)))
        print('compiling %d files, %d at a time' % (len(sources), jobs), file=sys.stderr, flush=True)
        with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
            work = {pool.submit(self.compile, s): s for s in sources}
            try:
                for finished in concurrent.futures.as_completed(work):
                    objects.append(finished.result())
                    done += effort[work[finished]]
                    progress(start + (end - start) * done / size, 'Compiling the game (%d of %d)' % (len(objects), len(sources)))
            except BaseException:
                self.stop()
                raise
        return sorted(objects)

    def link(self, objects, target):
        words = []
        for word in self.words['link']:
            words += objects if word == '@GAME@' else [word.replace('@KIT@', self.kit)]
        tool([*self.start, '--argv0', 'ld.lld', os.path.join(self.kit, 'clang', 'bin', 'lld'), '-flavor', 'gnu', *words, '--strip-all', '-o', target],
             'Putting the program together')
        os.chmod(target, 0o755)


def memory():
    with open('/proc/meminfo') as f:
        return int(re.search(r'MemAvailable:\s*(\d+)', f.read()).group(1)) << 10


def add_settings(new, own):
    """Adds the settings that came with a newer version, each with its explanation."""
    name = r'^\s*(\w+)\s*='
    with open(own) as f:
        have = f.read()
    with open(new) as f:
        blocks = f.read().strip().split('\n\n')
    known = set(re.findall(name, have, re.M))
    missing = [b for b in blocks if (n := re.search(name, b, re.M)) and n.group(1) not in known]
    if missing:
        with open(own, 'a') as f:
            f.write('\n' + '\n\n'.join(missing) + '\n')


def install(kit, folder):
    """The files around the program: the start script, libraries, the Steam part."""
    for base, _, names in os.walk(os.path.join(kit, 'game')):
        for name in names:
            source = os.path.join(base, name)
            target = os.path.join(folder, os.path.relpath(source, os.path.join(kit, 'game')))
            if name == 'settings.txt' and os.path.exists(target):
                add_settings(source, target)  # the player's own values stay
                continue
            os.makedirs(os.path.dirname(target), exist_ok=True)
            shutil.copy2(source, target + '.new')
            os.replace(target + '.new', target)


def make(kit, image, folder, pack):
    os.makedirs(folder, exist_ok=True)
    if shutil.disk_usage(folder).free < SPACE:
        raise Problem('There is too little free space: this needs %.1f GB.' % (SPACE / 1e9))
    work = os.path.join(folder, 'build')
    source, objects = os.path.join(work, 'source'), os.path.join(work, 'objects')
    shutil.rmtree(source, ignore_errors=True)
    for new in (source, objects, os.path.join(folder, 'disc')):
        os.makedirs(new, exist_ok=True)

    progress(0, 'Reading your disc image')
    iso = os.path.join(folder, 'disc', 'disc.iso')
    if os.path.realpath(image) != os.path.realpath(iso):
        copy_disc(image, iso + '.new')
        check(iso + '.new', work)
        os.replace(iso + '.new', iso)
    program = check(iso, work)
    shutil.copy2(program, os.path.join(folder, 'disc', PROGRAM))

    progress(0.07, 'Translating the game')
    disc('extract', iso, work, *OVERLAYS)
    entries, vectors, none = (os.path.join(work, n) for n in ('entries.txt', 'vu0', 'vu1'))
    for old in (entries,):
        if os.path.exists(old):
            os.remove(old)
    for name in (vectors, none, os.path.join(work, 'overlays')):
        shutil.rmtree(name, ignore_errors=True)
        os.makedirs(name)
    python = [sys.executable, '-I']
    tool([*python, os.path.join(SCRIPTS, 'prepare_overlays.py'), work, os.path.join(work, 'overlays'), entries], 'Reading the game')
    compiler = Compiler(kit, objects)

    def ours(name):
        return [*compiler.start, os.path.join(kit, 'bin', name)]

    tool([*ours('eerecomp'), program, '--entries', entries, '--overlays', os.path.join(work, 'overlays'), '--out', source], 'Translating the game')
    tool([*python, os.path.join(SCRIPTS, 'apply_hooks.py'), source], 'Adding the headset to the game')
    tool([*ours('vu0_programs'), program, vectors], 'Reading the vector programs')
    tool([*ours('vurecomp'), none, source, '--vu0-dir', vectors, '--elf', program], 'Translating the vector programs')

    progress(0.09, 'Compiling the game')
    last = 0.55 if pack == 'download' else 0.75 if pack else 0.96
    made = compiler.compile_all(glob.glob(os.path.join(source, '*.cpp')), 0.09, last)
    progress(last, 'Putting the program together')
    program_new = os.path.join(folder, 'ps2run.new')
    compiler.link(made, program_new)
    textures, notes = os.path.join(folder, 'textures'), []
    start = last + 0.01
    if pack == 'download':
        if os.path.exists(os.path.join(textures, '.complete')):
            pack = None
        else:
            got = os.path.join(folder, 'downloads', 'textures.zip')
            os.makedirs(os.path.dirname(got), exist_ok=True)
            if shutil.disk_usage(folder).free < PACK[1] + (2400 << 20) and not os.path.exists(got):
                notes.append('The HD textures were left out: they need 4.5 GB of free space.')
                pack = None
            elif os.path.exists(got) or download(PACK, got, lambda f: progress(start + 0.3 * f, 'Downloading the HD textures (%.1f of %.1f GB)' % (PACK[1] * f / 1e9, PACK[1] / 1e9))):
                pack, start = got, start + 0.3
            else:
                notes.append('The HD textures could not be downloaded. Try again later, or get the .zip from its thread on GBAtemp (the README has the link), choose it and set up again.')
                pack = None
    if pack:
        unpack_textures(pack, textures, start, 0.97)
        if os.path.dirname(pack) == os.path.join(folder, 'downloads'):
            os.remove(pack)
    progress(0.975, 'Getting the original cover for the Steam library')
    if not get_pictures(kit, folder):
        notes.append('The cover could not be downloaded, so the Steam library shows the game without one.')
    install(kit, folder)
    # the license texts stay beside the program
    licenses = os.path.join(os.path.dirname(kit), 'licenses')
    if os.path.isdir(licenses):
        shutil.rmtree(os.path.join(folder, 'licenses'), ignore_errors=True)
        shutil.copytree(licenses, os.path.join(folder, 'licenses'))
    # code that earlier versions translated while playing; it took the place of the VR game
    shutil.rmtree(os.path.join(folder, 'ee-live'), ignore_errors=True)
    os.replace(program_new, os.path.join(folder, 'ps2run'))
    shutil.rmtree(work, ignore_errors=True)
    for note in notes:
        print('@note ' + note, flush=True)
    print('@done', flush=True)


def main():
    def stop(*_):
        raise KeyboardInterrupt
    signal.signal(signal.SIGTERM, stop)
    try:
        if len(sys.argv) == 3 and sys.argv[1] == 'check':
            import tempfile
            with tempfile.TemporaryDirectory() as folder:
                image = sys.argv[2]
                if os.path.isfile(image) and is_raw(image):
                    # only the plain form can be searched, and making it takes a few seconds: look at it while building
                    print('@later', flush=True)
                    return 0
                check(image, folder)
                print('@done', flush=True)
        elif len(sys.argv) in (5, 6) and sys.argv[1] == 'make':
            make(os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3]), os.path.abspath(sys.argv[4]),
                 None if len(sys.argv) == 5 else 'download' if sys.argv[5] == 'download' else os.path.abspath(sys.argv[5]))
        elif len(sys.argv) == 4 and sys.argv[1] == 'pictures':
            if not get_pictures(os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3])):
                raise Problem('The cover could not be downloaded.')
            print('@done', flush=True)
        else:
            sys.exit(__doc__)
    except Problem as problem:
        print('@error %s' % problem, flush=True)
        return 1
    except OSError as error:
        print('@error %s' % error, flush=True)
        return 1
    except KeyboardInterrupt:
        print('@error Stopped.', flush=True)
        return 1
    return 0


sys.exit(main())
