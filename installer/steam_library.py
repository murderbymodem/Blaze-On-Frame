#!/usr/bin/env python3
"""Adds the game to the Steam library as a VR title, or takes it out again.

usage: steam_library.py add <folder of the game>       write the entry now if Steam is not
                                                       running, else when it next closes
       steam_library.py restart <folder of the game>   close Steam, write the entry, start Steam
       steam_library.py remove <folder of the game>
       steam_library.py state <folder of the game>     prints "yes", "waiting" or "no"

Steam reads its list of other games (shortcuts.vdf) when it starts and may write
its own copy back when it closes. So the entry is only written while Steam is not
running. A copy of the old list is kept next to it.
"""
import glob
import os
import shutil
import signal
import struct
import subprocess
import sys
import time
import zlib

NAME = 'Gungriffon Blaze VR'
OLD_NAMES = (b'Gun\x47riffon Blaze VR', b'Gun\x47riffon Blaze')  # a wrong spelling, from earlier versions
SERVICE = 'blaze-on-frame-steam'
HOME = os.path.expanduser('~')
ART = {'cover': 'p', 'wide': '', 'hero': '_hero', 'logo': '_logo', 'icon': '_icon'}  # our file: what Steam adds to the number


# --- Steam's binary list: name and value pairs, kept in order, unknown ones included

def read_list(data):
    at = 0

    def text():
        nonlocal at
        end = data.index(b'\0', at)
        value, at = data[at:end], end + 1
        return value

    def pairs():
        nonlocal at
        result = []
        while True:
            kind = data[at]
            at += 1
            if kind == 8:
                return result
            name = text()
            if kind == 0:
                value = pairs()
            elif kind == 1:
                value = text()
            elif kind in (2, 3, 4, 6):
                value, at = data[at:at + 4], at + 4
            elif kind in (7, 10):
                value, at = data[at:at + 8], at + 8
            else:
                raise ValueError('unknown kind %d in the list' % kind)
            result.append([kind, name, value])

    result = pairs()
    if at != len(data):
        raise ValueError('the list goes on after its end')
    return result


def write_list(pairs):
    out = b''
    for kind, name, value in pairs:
        out += bytes([kind]) + name + b'\0' + (write_list(value) if kind == 0 else value + b'\0' if kind == 1 else value)
    return out + b'\x08'


def get(entry, name):
    """Steam has written these names with different capitals over the years."""
    for pair in entry:
        if pair[1].lower() == name.lower().encode():
            return pair
    return None


def put(entry, name, value):
    kind = 1 if isinstance(value, str) else 2
    raw = value.encode() if kind == 1 else struct.pack('<I', value & 0xffffffff)
    pair = get(entry, name)
    if pair:
        pair[0], pair[2] = kind, raw
    else:
        entry.append([kind, name.encode(), raw])


# --- the files

def steam_folders():
    found = []
    for path in ('.local/share/Steam', '.steam/steam', '.steam/root'):
        real = os.path.realpath(os.path.join(HOME, path))
        if os.path.isdir(os.path.join(real, 'userdata')) and real not in found:
            found.append(real)
    return found


def users(steam):
    """The folders of the player who signed in last; of everyone if that is not known."""
    folders = [p for p in glob.glob(os.path.join(steam, 'userdata', '[0-9]*')) if os.path.basename(p) != '0' and os.path.isdir(p)]
    try:
        with open(os.path.join(steam, 'config', 'loginusers.vdf'), errors='replace') as f:
            words = f.read().split('"')[1::2]
        number = recent = None
        for i, word in enumerate(words):
            if word.isdigit() and len(word) == 17:
                number = word
            elif word.lower() == 'mostrecent' and words[i + 1] == '1':
                recent = number
        chosen = [p for p in folders if recent and os.path.basename(p) == str(int(recent) - 76561197960265728)]
        if chosen:
            return chosen
    except (OSError, IndexError):
        pass
    return folders


def ours(entry, game):
    exe = get(entry, 'Exe')
    return bool(exe) and exe[2].decode(errors='replace').strip('"') == os.path.join(game, 'play.sh')


def change(user, game, add):
    """Writes the new list. Returns whether the game was in the old one."""
    path = os.path.join(user, 'config', 'shortcuts.vdf')
    old = b''
    if os.path.exists(path):
        with open(path, 'rb') as f:
            old = f.read()
    tree = read_list(old) if old else [[0, b'shortcuts', []]]
    top = get(tree, 'shortcuts')
    if top is None or top[0] != 0:
        raise ValueError('%s has no list of games' % path)
    entries = top[2]
    mine = [e for e in entries if e[0] == 0 and ours(e[2], game)]
    if not add and not mine:
        return False
    if add:
        if mine:
            entry = mine[0][2]
        else:
            entry = []
            entries.append([0, b'', entry])
        exe = '"%s"' % os.path.join(game, 'play.sh')
        number = get(entry, 'appid')
        number = struct.unpack('<I', number[2])[0] if number and number[0] == 2 else 0
        number = number or zlib.crc32((exe + NAME).encode()) | 0x80000000
        put(entry, 'appid', number)
        if get(entry, 'AppName') is None or get(entry, 'AppName')[2] in OLD_NAMES:
            put(entry, 'AppName', NAME)
        put(entry, 'Exe', exe)
        put(entry, 'StartDir', '"%s"' % game)
        put(entry, 'icon', os.path.join(game, 'art', 'icon.png'))
        for name, value in (('ShortcutPath', ''), ('LaunchOptions', ''), ('IsHidden', 0), ('AllowDesktopConfig', 1), ('AllowOverlay', 1)):
            if get(entry, name) is None:
                put(entry, name, value)
        put(entry, 'OpenVR', 1)  # "Include in VR Library"
        for name, value in (('Devkit', 0), ('DevkitGameID', ''), ('DevkitOverrideAppID', 0), ('LastPlayTime', 0), ('FlatpakAppID', '')):
            if get(entry, name) is None:
                put(entry, name, value)
        if get(entry, 'tags') is None:
            entry.append([0, b'tags', []])
        put_art(user, game, number)
    else:
        top[2] = [e for e in entries if e not in mine]
        for e in mine:
            number = get(e[2], 'appid')
            if number:
                for suffix in ART.values():
                    for picture in glob.glob(os.path.join(user, 'config', 'grid', '%d%s.*' % (struct.unpack('<I', number[2])[0], suffix))):
                        os.remove(picture)
    for i, entry in enumerate(top[2]):
        entry[1] = str(i).encode()
    new = write_list(tree)
    if new == old:
        return bool(mine)
    read_list(new)  # must be readable before it replaces anything
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if old:
        copy = path + '.before-blaze-on-frame'
        if not os.path.exists(copy):
            shutil.copy2(path, copy)
    with open(path + '.new', 'wb') as f:
        f.write(new)
        f.flush()
        os.fsync(f.fileno())
    os.replace(path + '.new', path)
    return bool(mine)


def put_art(user, game, number):
    grid = os.path.join(user, 'config', 'grid')
    os.makedirs(grid, exist_ok=True)
    for name, suffix in ART.items():
        for ending in ('png', 'jpg'):  # a player's own pictures may be either
            picture = os.path.join(game, 'art', '%s.%s' % (name, ending))
            if os.path.exists(picture):
                target = os.path.join(grid, '%d%s' % (number, suffix))
                for old in glob.glob(target + '.*'):
                    os.remove(old)
                shutil.copyfile(picture, target + '.' + ending)
                break


def change_all(game, add):
    done = []
    for steam in steam_folders():
        for user in users(steam):
            change(user, game, add)
            done.append(user)
    if not done:
        raise ValueError('no Steam account was found on this headset')
    return done


def listed(game):
    for steam in steam_folders():
        for user in users(steam):
            try:
                with open(os.path.join(user, 'config', 'shortcuts.vdf'), 'rb') as f:
                    top = get(read_list(f.read()), 'shortcuts')
                if top and any(ours(e[2], game) for e in top[2] if e[0] == 0):
                    return True
            except (OSError, ValueError, IndexError):
                pass
    return False


# --- Steam itself

def steam_process():
    for path in glob.glob('/proc/[0-9]*'):
        try:
            if os.stat(path).st_uid != os.getuid():
                continue
            with open(path + '/comm') as f:
                if f.read().strip() != 'steam':
                    continue
            with open(path + '/stat') as f:
                if f.read().rpartition(')')[2].split()[0] == 'Z':
                    continue
            return int(os.path.basename(path))
        except (OSError, ValueError, IndexError):
            continue
    return 0


def alive(pid):
    try:
        with open('/proc/%d/stat' % pid) as f:
            return f.read().rpartition(')')[2].split()[0] != 'Z'
    except OSError:
        return False


def wait_for_end(pid, seconds):
    end = time.monotonic() + seconds
    while alive(pid):
        if time.monotonic() > end:
            return False
        time.sleep(0.05)
    return True


def say(text):
    print(time.strftime('%H:%M:%S ') + text, file=sys.stderr, flush=True)


def outside(game, *what):
    """Runs this script on, even when Steam and everything it started goes."""
    script = os.path.abspath(__file__)
    log = os.path.join(game, 'logs', 'steam.txt')
    os.makedirs(os.path.dirname(log), exist_ok=True)
    command = [sys.executable, '-I', script, *what, game]
    subprocess.run(['systemctl', '--user', 'stop', SERVICE + '.service'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) if shutil.which('systemctl') else None
    if shutil.which('systemd-run'):
        done = subprocess.run(['systemd-run', '--user', '--quiet', '--collect', '--unit=' + SERVICE, '-p', 'StandardOutput=append:' + log,
                               '-p', 'StandardError=append:' + log, *command], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if done.returncode == 0:
            return
    with open(log, 'a') as f:
        subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=f, stderr=f, start_new_session=True)


def pending(game):
    return os.path.join(game, 'add-to-steam')


def at_next_start(game, on):
    """Writes the entry when the headset starts, before Steam does, should nothing else have done it."""
    folder = os.path.join(HOME, '.config', 'systemd', 'user')
    unit = SERVICE + '-start.service'
    path, link = os.path.join(folder, unit), os.path.join(folder, 'default.target.wants', unit)
    if on:
        os.makedirs(os.path.dirname(link), exist_ok=True)
        with open(path, 'w') as f:
            f.write('[Unit]\nDescription=Add Gungriffon Blaze VR to the Steam library\n'
                    'Before=graphical-session-pre.target graphical-session.target\n\n'
                    '[Service]\nType=oneshot\nTimeoutStartSec=20\n'
                    'ExecStart="%s" -I "%s" now "%s"\n' % (sys.executable, os.path.abspath(__file__), game))
        if not os.path.lexists(link):
            os.symlink(path, link)
    else:
        for old in (link, path):
            if os.path.lexists(old):
                os.remove(old)


def write_now(game):
    """While Steam is not running."""
    if not os.path.exists(pending(game)):
        at_next_start(game, False)
        return
    for user in change_all(game, True):
        say('added to the Steam library of account %s' % os.path.basename(user))
    os.remove(pending(game))
    at_next_start(game, False)


def wait(game):
    pid = steam_process()
    while pid:
        say('waiting for Steam (process %d) to close' % pid)
        while not wait_for_end(pid, 3600):
            pass
        write_now(game)
        return
    write_now(game)


def restart(game):
    pid = steam_process()
    if pid:
        with open('/proc/%d/cmdline' % pid, 'rb') as f:
            command = [w.decode(errors='surrogateescape') for w in f.read().split(b'\0') if w]
        with open('/proc/%d/environ' % pid, 'rb') as f:
            environment = dict(w.decode(errors='surrogateescape').split('=', 1) for w in f.read().split(b'\0') if b'=' in w)
        say('closing Steam (process %d: %s)' % (pid, ' '.join(command)[:300]))
        time.sleep(1.5)  # so that the player sees the last message
        starter = shutil.which('steam') or os.path.join(HOME, '.steam', 'root', 'steam.sh')
        try:
            subprocess.Popen([starter, '-shutdown'], env=environment, stdin=subprocess.DEVNULL, start_new_session=True)
        except OSError as error:
            say('%s: %s' % (starter, error))
        if not wait_for_end(pid, 40):
            say('Steam did not close by itself; asking its process')
            os.kill(pid, signal.SIGTERM)
            if not wait_for_end(pid, 30):
                say('Steam is still running. The game is added the next time it closes.')
                wait(game)
                return
        say('Steam has closed')
        write_now(game)
        # on the headset the system starts Steam again; elsewhere we do
        for _ in range(40):
            if steam_process():
                say('Steam is starting again')
                return
            time.sleep(0.5)
        say('starting Steam')
        again = [starter, *[w for w in command[1:] if w.startswith('-') and w != '-shutdown']]
        subprocess.Popen(again, env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
        return
    write_now(game)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    what, game = sys.argv[1], os.path.abspath(sys.argv[2])
    try:
        if what in ('add', 'restart'):
            if not any(users(s) for s in steam_folders()):
                raise ValueError('no Steam account was found on this headset')
            with open(pending(game), 'w'):
                pass
            if not steam_process():
                write_now(game)
                print('added')
                return 0
            at_next_start(game, True)
            outside(game, 'do-restart' if what == 'restart' else 'wait')
            print('waiting')
        elif what == 'wait':
            wait(game)
        elif what == 'do-restart':
            restart(game)
        elif what == 'now':
            write_now(game)
        elif what == 'remove':
            if os.path.exists(pending(game)):
                os.remove(pending(game))
            at_next_start(game, False)
            if steam_process() and listed(game):
                print('@error Close Steam first: it would put the entry back. Or remove the game in Steam: Manage, Remove non-Steam game.')
                return 1
            if steam_folders():
                change_all(game, False)
        elif what == 'state':
            print('waiting' if os.path.exists(pending(game)) else 'yes' if listed(game) else 'no')
        else:
            sys.exit(__doc__)
    except (OSError, ValueError, IndexError, struct.error) as error:
        print('@error The Steam library could not be changed: %s' % error, flush=True)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
