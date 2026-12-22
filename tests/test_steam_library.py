#!/usr/bin/env python3
"""Tests installer/steam_library.py on made-up Steam folders. Nothing real is touched."""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unittest

SCRIPT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'installer', 'steam_library.py')
USER = 12345


def entry(number, name, **more):
    out = b'\0' + str(number).encode() + b'\0' + b'\x02appid\0' + struct.pack('<I', 0x90000000 + number) + b'\x01AppName\0' + name.encode() + b'\0'
    out += b'\x01Exe\0"/bin/' + name.encode() + b'"\0' + b'\x02OpenVR\0' + struct.pack('<I', 0) + b'\x07Later\0' + bytes(range(8))
    return out + b'\0tags\0' + b'\x010\0favorite\0' + b'\x08\x08'


class Library(unittest.TestCase):
    def setUp(self):
        self.home = os.path.realpath(tempfile.mkdtemp())
        self.steam = os.path.join(self.home, '.local', 'share', 'Steam')
        for user in (USER, 777, 0):
            os.makedirs(os.path.join(self.steam, 'userdata', str(user), 'config'))
        os.makedirs(os.path.join(self.steam, 'config'))
        os.makedirs(os.path.join(self.home, '.steam'))
        os.symlink(self.steam, os.path.join(self.home, '.steam', 'steam'))
        with open(os.path.join(self.steam, 'config', 'loginusers.vdf'), 'w') as f:
            f.write('"users"\n{\n"%d"\n{\n"AccountName" "a"\n"MostRecent" "0"\n}\n"%d"\n{\n"AccountName" "b"\n"MostRecent" "1"\n}\n}\n'
                    % (777 + 76561197960265728, USER + 76561197960265728))
        self.game = os.path.join(self.home, 'games', 'Blaze Ü')
        os.makedirs(os.path.join(self.game, 'art'))
        for name in ('cover', 'wide', 'hero', 'logo', 'icon'):
            with open(os.path.join(self.game, 'art', name + '.png'), 'w') as f:
                f.write(name)
        self.config = os.path.join(self.steam, 'userdata', str(USER), 'config')
        self.list = os.path.join(self.config, 'shortcuts.vdf')
        self.before = b'\0shortcuts\0' + entry(0, 'One') + entry(1, 'Two') + b'\x08\x08'
        # programs called systemctl or systemd-run must not be found
        self.tools = os.path.join(self.home, 'tools')
        os.makedirs(self.tools)

    def tearDown(self):
        shutil.rmtree(self.home)

    def run_it(self, what, code=0):
        done = subprocess.run([sys.executable, '-I', SCRIPT, what, self.game], env={'HOME': self.home, 'PATH': self.tools}, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL, universal_newlines=True)
        self.assertEqual(done.returncode, code, done.stdout)
        return done.stdout.strip()

    def read(self):
        with open(self.list, 'rb') as f:
            return f.read()

    def start_list(self):
        with open(self.list, 'wb') as f:
            f.write(self.before)

    def test_add_twice_and_remove(self):
        self.start_list()
        self.assertEqual(self.run_it('state'), 'no')
        self.assertEqual(self.run_it('add'), 'added')
        one = self.read()
        self.assertTrue(one.startswith(self.before[:-2]))  # the other games are as they were
        self.assertIn(b'\x01AppName\0Gungriffon Blaze VR\0', one)
        self.assertIn(b'\x02OpenVR\0\x01\0\0\0', one[len(self.before) - 2:])
        self.assertEqual(self.run_it('add'), 'added')
        self.assertEqual(self.read(), one)
        self.assertEqual(self.run_it('state'), 'yes')
        pictures = sorted(os.listdir(os.path.join(self.config, 'grid')))
        number = pictures[0].split('.')[0].split('_')[0].rstrip('p')
        self.assertGreaterEqual(int(number), 0x80000000)
        self.assertEqual(pictures, sorted(number + s + '.png' for s in ('p', '', '_hero', '_logo', '_icon')))
        self.assertFalse(os.path.exists(os.path.join(self.steam, 'userdata', '777', 'config', 'shortcuts.vdf')))
        self.run_it('remove')
        self.assertEqual(self.read(), self.before)
        self.assertEqual(os.listdir(os.path.join(self.config, 'grid')), [])
        with open(self.list + '.before-blaze-on-frame', 'rb') as f:
            self.assertEqual(f.read(), self.before)

    def test_first_game(self):
        self.run_it('add')
        self.assertTrue(self.read().startswith(b'\0shortcuts\0\0' + b'0\0'))
        self.assertTrue(self.read().endswith(b'\0tags\0\x08\x08\x08\x08'))

    def test_players_changes_stay(self):
        self.run_it('add')
        with open(self.list, 'wb') as f:
            pass
        os.remove(self.list)
        self.run_it('add')
        changed = self.read().replace(b'Gungriffon Blaze VR', b'My Griffon').replace(b'LaunchOptions\0', b'LaunchOptions\0X=1 %command%')
        with open(self.list, 'wb') as f:
            f.write(changed)
        self.run_it('add')
        self.assertEqual(self.read(), changed)

    def test_the_old_name_goes(self):
        self.run_it('add')
        new = self.read()
        for old in (b'Gun\x47riffon Blaze VR', b'Gun\x47riffon Blaze'):
            with open(self.list, 'wb') as f:
                f.write(new.replace(b'Gungriffon Blaze VR', old))
            self.assertNotEqual(self.read(), new)
            self.run_it('add')
            self.assertEqual(self.read(), new)

    def test_damaged_list_is_left_alone(self):
        for bad in (self.before[:-9], self.before + b'x', b'\0shortcuts\0\x09a\0'):
            with open(self.list, 'wb') as f:
                f.write(bad)
            self.assertIn('@error', self.run_it('add', 1))
            self.assertEqual(self.read(), bad)

    def test_no_steam(self):
        shutil.rmtree(self.steam)
        self.assertIn('no Steam account', self.run_it('add', 1))

    def fake_steam(self, closes, starts_again):
        """A program called steam, which writes its old list back when it closes, as Steam does."""
        program = os.path.join(self.home, 'steam')
        shutil.copy2(shutil.which('sleep'), program)
        with open(os.path.join(self.tools, 'steam'), 'w') as f:
            f.write('#!/bin/bash\nPATH=/usr/bin:/bin\nif [ "$1" = -shutdown ]; then\n  %s\nelse\n  echo "$@" > %s/started; exec %s 20\nfi\n' % (
                'cp %s/old %s; kill $(cat %s/pid)' % (self.home, self.list, self.home) if closes else 'true', self.home, program))
        os.chmod(os.path.join(self.tools, 'steam'), 0o755)
        self.start_list()
        shutil.copy2(self.list, os.path.join(self.home, 'old'))
        env = {'HOME': self.home, 'PATH': self.tools}
        process = subprocess.Popen([program, '60'], env=env)
        self.addCleanup(process.kill)
        with open(os.path.join(self.home, 'pid'), 'w') as f:
            f.write(str(process.pid))
        import threading
        threading.Thread(target=process.wait, daemon=True).start()
        if starts_again:
            def again():
                process.wait()
                time.sleep(0.6)
                second = subprocess.Popen([program, '8'], env=env)
                self.addCleanup(second.kill)
                second.wait()
            threading.Thread(target=again, daemon=True).start()
        return process

    def until(self, state, seconds):
        end = time.time() + seconds
        while time.time() < end:
            if self.run_it('state') == state:
                return True
            time.sleep(0.2)
        return False

    def test_restart(self):
        self.fake_steam(True, True)
        self.assertEqual(self.run_it('restart'), 'waiting')
        self.assertEqual(self.read(), self.before)  # not while it runs
        self.assertTrue(self.until('yes', 10))
        time.sleep(1.5)
        self.assertFalse(os.path.exists(os.path.join(self.home, 'started')))  # the system had started it again
        self.assertFalse(os.path.lexists(os.path.join(self.home, '.config/systemd/user/default.target.wants/blaze-on-frame-steam-start.service')))

    def test_waits_for_steam_to_close(self):
        process = self.fake_steam(True, True)
        self.assertEqual(self.run_it('add'), 'waiting')
        self.assertTrue(os.path.exists(os.path.join(self.home, '.config/systemd/user/default.target.wants/blaze-on-frame-steam-start.service')))
        self.assertFalse(self.until('yes', 1.5))
        process.kill()
        self.assertTrue(self.until('yes', 5))


if __name__ == '__main__':
    unittest.main()
