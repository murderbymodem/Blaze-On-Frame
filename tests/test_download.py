#!/usr/bin/env python3
"""Checks that the installer gets a file from its second address when the first one fails.

usage: python3 -I tests/test_download.py
"""
import contextlib
import hashlib
import http.server
import io
import os
import tempfile
import threading
import types

source = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'installer', 'build_game.py')
game = types.ModuleType('build_game')
game.__file__ = source
with open(source) as f:
    exec(compile(f.read().replace('\nsys.exit(main())', ''), source, 'exec'), game.__dict__)
game.time = types.SimpleNamespace(sleep=lambda _: None)

FILE = os.urandom(3 << 20)
asked = []


class Server(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        asked.append((self.path, self.headers.get('Range')))
        start = int((self.headers.get('Range') or 'bytes=0-').split('=')[1].split('-')[0])
        body = FILE[start:]
        if self.path == '/gone':
            return self.send_error(404)
        if self.path == '/page':  # what a file host shows when it has deleted a file
            body, kind = b'<html>This file is not available</html>', 'text/html'
        else:
            kind = 'application/zip'
        if self.path == '/other':
            body = bytes(len(FILE))[start:]
        if self.path == '/breaks':  # half of the file, then nothing any more
            if start:
                return self.send_error(503)
            body = FILE[:len(FILE) // 2]
        self.send_response(206 if start else 200)
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        with contextlib.suppress(OSError):
            self.wfile.write(body)

    def log_message(self, *_):
        pass


server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Server)
threading.Thread(target=server.serve_forever, daemon=True).start()
base = 'http://127.0.0.1:%d' % server.server_port


def check(paths, works, last):
    asked.clear()
    with tempfile.TemporaryDirectory() as folder:
        target = os.path.join(folder, 'file.zip')
        addresses = tuple(base + p for p in paths)
        what = (addresses if len(paths) > 1 else addresses[0], len(FILE), hashlib.sha256(FILE).hexdigest())
        with contextlib.redirect_stderr(io.StringIO()):
            got = game.download(what, target, lambda _: None)
        assert got == works == os.path.exists(target), (paths, got)
        if works:
            with open(target, 'rb') as f:
                assert f.read() == FILE, paths
        assert asked[-1] == last, (paths, asked[-1])
    print('ok', *paths)


check(['/good'], True, ('/good', None))
check(['/good', '/unused'], True, ('/good', None))
for first in '/gone', '/page', '/other':
    check([first, '/good'], True, ('/good', None))
check(['/breaks', '/good'], True, ('/good', 'bytes=%d-' % (len(FILE) // 2)))  # goes on where the first one stopped
check(['/gone', '/other'], False, ('/other', None))
print('OK')
