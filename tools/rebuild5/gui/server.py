# SPDX-License-Identifier: GPL-3.0-or-later
"""Serves the pages of the window (..\\gui-web\\dist) and their data, to this computer only. app.py starts it.

It listens on 127.0.0.1 only. Every call for data needs the token that is made at each start and given to the page in
its address. It never connects to anything else.
"""
import ctypes
import hmac
import json
import os
import secrets
import socket
import subprocess
import sys
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from core import Refused, Session

PAGES = HERE.parent / 'gui-web' / 'dist'
TYPES = {'.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8',
         '.svg': 'image/svg+xml', '.png': 'image/png', '.jpg': 'image/jpeg', '.ico': 'image/x-icon', '.woff2': 'font/woff2'}
IDLE_SECONDS = 600


class Dialogs:
    """What the page needs from Windows when it is shown in the browser. app.py has the same for its own window.

    The folder and file dialogs are shown one at a time, each in a small process of its own.
    """

    def __init__(self):
        self.process, self.lock = None, threading.Lock()

    def look(self, dark):
        pass

    def show(self):
        return False                        # the browser has to do it

    def ask(self, title, folder, start):
        if not self.lock.acquire(blocking=False):
            raise Refused('A dialog is open already. Look for it behind the browser.')
        try:
            self.process = subprocess.Popen([Path(sys.executable).with_name('python.exe'), HERE / 'dialog.py'], stdin=subprocess.PIPE,
                                            stdout=subprocess.PIPE, creationflags=subprocess.CREATE_NO_WINDOW)
            answer, _ = self.process.communicate(json.dumps({'title': title, 'folder': folder, 'start': start}).encode())
            return json.loads(answer or b'""')
        finally:
            self.process = None
            self.lock.release()

    def close(self):
        process = self.process
        if process:
            process.kill()


class Server(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = False         # on Windows it would let another program take the same port

    def __init__(self, session, pages=PAGES, windows=None):
        self.session, self.pages, self.token = session, Path(pages).resolve(), secrets.token_urlsafe(32)
        self.dialogs, self.idle, self.ended, self.asked = windows or Dialogs(), 0, threading.Event(), 0
        super().__init__(('127.0.0.1', 0), Handler)
        self.origin = f'http://127.0.0.1:{self.server_port}'
        look = {True: '&look=dark', False: '&look=light'}.get(session.settings.memory.get('dark'), '')
        self.address = f'{self.origin}/#token={self.token}{look}'

    def server_bind(self):
        self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        super().server_bind()

    def handle_error(self, request, client_address):
        pass                            # the browser went away in the middle of an answer

    def end_when_unused(self, step=5, limit=IDLE_SECONDS):
        """No page has asked for anything for a while, and nothing is running."""
        while not self.ended.wait(step):
            self.idle += step
            if self.idle >= limit and not self.session.busy():
                self.end(False)

    def end(self, stop_build):
        self.dialogs.close()
        self.session.end(stop_build)
        self.ended.set()
        threading.Thread(target=self.shutdown).start()


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    timeout = 120

    def log_message(self, *_):
        pass

    def answer(self, status, body, kind='application/json; charset=utf-8'):
        if not isinstance(body, bytes):
            body = json.dumps(body).encode()
        self.send_response(status)
        for name, value in {
                'Content-Type': kind, 'Content-Length': len(body), 'Cache-Control': 'no-store', 'X-Content-Type-Options': 'nosniff',
                'Referrer-Policy': 'no-referrer', 'Cross-Origin-Resource-Policy': 'same-origin',
                'Content-Security-Policy': "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; font-src 'self'; "
                                           "connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"}.items():
            self.send_header(name, str(value))
        self.end_headers()
        self.wfile.write(body)

    def allowed(self, api):
        """Only our own page: the right address (not a name that leads here), the right origin, the token."""
        self.close_connection = True
        if self.headers.get('Host') != self.server.origin.removeprefix('http://'):
            self.answer(403, {'error': 'wrong address'})
        elif self.headers.get('Origin') not in (None, self.server.origin):
            self.answer(403, {'error': 'wrong origin'})
        elif api and not hmac.compare_digest(self.headers.get('X-Token', '').encode(), self.server.token.encode()):
            self.answer(401, {'error': 'wrong token'})
        else:
            self.close_connection = False
            return True
        self.drop_body()
        return False

    def drop_body(self):
        """After a refusal."""
        length = self.headers.get('Content-Length', '')
        if length.isdecimal() and int(length) <= 100_000:
            self.connection.settimeout(1)
            try:
                self.rfile.read(int(length))            # Windows drops the answer if the body is left unread
            except OSError:
                pass

    def do_GET(self):
        url = urlsplit(self.path)
        if not self.allowed(url.path.startswith('/api/')):
            return
        if url.path == '/api/state':
            self.server.idle, self.server.asked = 0, time.monotonic()
            start = parse_qs(url.query).get('log', ['0'])[0]
            self.answer(200, self.server.session.view(int(start) if start.isdecimal() else 0))
        elif url.path == '/api/setup':
            self.answer(200, self.server.session.setup())
        elif url.path.startswith('/api/'):
            self.answer(404, {'error': 'not known'})
        else:
            file = (self.server.pages / (url.path.lstrip('/') or 'index.html')).resolve()
            if file.is_relative_to(self.server.pages) and file.suffix in TYPES and file.is_file():
                self.answer(200, file.read_bytes(), TYPES[file.suffix])
            elif url.path == '/':
                self.answer(500, b'The pages have not been built. See gui\\README.md.', 'text/plain; charset=utf-8')
            else:
                self.answer(404, b'not found', 'text/plain; charset=utf-8')

    def do_POST(self):
        action = getattr(self, 'post_' + self.path.removeprefix('/api/').replace('-', '_'), None) if self.path.startswith('/api/') else None
        if not self.allowed(True):
            return
        length = self.headers.get('Content-Length', '')
        if not action or not length.isdecimal() or int(length) > 100_000 or self.headers.get('Content-Type') != 'application/json':
            self.close_connection = True
            self.answer(404 if not action else 400, {'error': 'not known'})
            self.drop_body()
            return
        try:
            body = json.loads(self.rfile.read(int(length)))
            if not isinstance(body, dict):
                raise ValueError
        except ValueError:
            self.answer(400, {'error': 'not JSON'})
            return
        self.server.idle = 0
        try:
            self.answer(200, action(self.server.session, body) or {})
        except Refused as reason:
            self.answer(409, {'error': str(reason)})

    # Each takes only what is named here. None takes a command or a program to run.
    def post_setup(self, session, body):
        values = body.get('values')
        return session.save_setup(values if isinstance(values, dict) else {})

    def post_choose(self, session, body):
        session.choose(**{name: body[name] for name in ('whole', 'first', 'last') if name in body})

    def post_browse(self, session, body):
        name = body.get('name')
        chosen = self.server.dialogs.ask(*session.field_for_dialog(name))
        return {'value': session.chosen_in_dialog(name, chosen) if chosen else None}

    def post_check(self, session, body):
        session.start_check()

    def post_stop_check(self, session, body):
        session.stop_check()

    def post_plan(self, session, body):
        return session.plan_build()

    def post_build(self, session, body):
        accepted = body.get('accepted')
        session.start_build(body.get('dry') is True, accepted if isinstance(accepted, list) else ())

    def post_stop(self, session, body):
        session.stop_build()

    def post_look(self, session, body):
        session.remember(dark=body.get('dark') is True)
        self.server.dialogs.look(body.get('dark') is True)

    def post_show(self, session, body):
        return {'shown': self.server.dialogs.show()}

    def post_open_output(self, session, body):
        what = body.get('what')
        place = session.output(what if isinstance(what, str) else '')
        if place.is_dir():
            os.startfile(place)
        else:
            open_text(place)

    def post_open_notices(self, session, body):
        names = {'notices': 'THIRD-PARTY-NOTICES.md', 'readme': 'README.md', 'licences': 'LICENSES'}
        name = names.get(body.get('what')) if isinstance(body.get('what'), str) else None
        file = session.tool_folder / name if name else None
        if not file or not file.exists():
            raise Refused('That file is not beside the tool.')
        if file.is_dir():
            os.startfile(file)
        else:
            open_text(file)

    def post_quit(self, session, body):
        self.close_connection = True
        self.server.end(body.get('stop_build') is True)


def open_text(file):
    try:
        os.startfile(file)
    except OSError:                         # Windows has no program for .md files
        subprocess.Popen(['notepad.exe', file])


def running_already(data):
    """(address, its window was brought to the front) of an earlier start that still answers, or (None, False)."""
    try:
        saved = json.loads((data / 'server.json').read_text(encoding='utf-8'))
        ctypes.windll.user32.AllowSetForegroundWindow(int(saved['pid']))
        address = f'http://127.0.0.1:{int(saved["port"])}'
        request = urllib.request.Request(f'{address}/api/show', b'{}', {'X-Token': saved['token'], 'Content-Type': 'application/json'})
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=5) as answer:
            return f'{address}/#token={saved["token"]}', json.loads(answer.read())['shown']
    except (OSError, ValueError, KeyError, TypeError):
        return None, False


def write_note(server, data):
    """For running_already."""
    data.mkdir(parents=True, exist_ok=True)
    note = data / 'server.json'
    note.write_text(json.dumps({'port': server.server_port, 'token': server.token, 'pid': os.getpid()}), encoding='utf-8')
    return note


def in_browser(tool, data, show=os.startfile):
    server = Server(Session(tool, data))
    note = write_note(server, data)
    threading.Thread(target=server.end_when_unused, daemon=True).start()
    try:
        show(server.address)
        server.serve_forever()
    except KeyboardInterrupt:
        server.session.end(False)
    finally:
        note.unlink(missing_ok=True)
