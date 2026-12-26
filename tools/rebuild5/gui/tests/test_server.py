# SPDX-License-Identifier: GPL-3.0-or-later
"""The real server with the stand-in tool in fake\\, called over HTTP as the browser does."""
import http.client
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import unittest.mock
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from core import Session
from server import Server

CONFIG = """[game]
game_base = '{0}\\base.nsp'
game_update = '{0}\\update.nsp'
keys = '{0}\\keys'
[folders]
work = '{0}\\work'
output = '{0}\\output'
[options]
variant = '1080'
"""
STAGES = ['s10_inputs', 's50_runtime', 's60_app', 's65_package']


def lives(pid):
    text = subprocess.run(['tasklist', '/NH', '/FI', f'PID eq {pid}'], capture_output=True, text=True, creationflags=subprocess.CREATE_NO_WINDOW).stdout
    return str(pid) in text


class Base(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.top = Path(self.temp.name).resolve()
        for name in ('tool', 'pages'):
            (self.top / name).mkdir()
        (self.top / 'pages/index.html').write_text('<p>page</p>')
        (self.top / 'pages/app.js').write_text('1')
        (self.top / 'secret.html').write_text('outside the pages')
        (self.top / 'tool/rebuild5.py').write_bytes((HERE / 'fake/rebuild5.py').read_bytes())
        (self.top / 'tool/rebuild5.toml').write_text(CONFIG.format(self.top), encoding='utf-8')
        self.work = self.top / 'work'
        self.server = None
        self.open()

    def tearDown(self):
        os.environ.pop('FAKE_SECONDS', None)
        os.environ.pop('FAKE_FAIL', None)
        self.close(stop_build=True)
        self.temp.cleanup()

    def open(self):
        self.server = Server(Session(self.top / 'tool', self.top / 'data'), self.top / 'pages')
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.until(lambda s: s['ready'])

    def close(self, stop_build):
        if self.server:
            self.server.end(stop_build)
            end = time.monotonic() + 10
            while stop_build and self.server.session.busy() and time.monotonic() < end:
                time.sleep(0.05)
            self.server.server_close()
            self.server = None

    def raw(self, method, path, body=None, **headers):
        connection = http.client.HTTPConnection('127.0.0.1', self.server.server_port, timeout=20)
        data = None if body is None else json.dumps(body).encode()
        send = {'X-Token': self.server.token, **({'Content-Type': 'application/json'} if data is not None else {}),
                **{k.replace('_', '-'): v for k, v in headers.items()}}
        connection.request(method, path, data, {k: v for k, v in send.items() if v is not None})
        answer = connection.getresponse()
        text = answer.read()
        connection.close()
        return answer, text

    def post(self, name, status=200, **body):
        answer, text = self.raw('POST', f'/api/{name}', body)
        self.assertEqual(answer.status, status, text)
        return json.loads(text)

    def state(self, log=0):
        answer, text = self.raw('GET', f'/api/state?log={log}')
        self.assertEqual(answer.status, 200, text)
        return json.loads(text)

    def until(self, condition, seconds=30):
        end = time.monotonic() + seconds
        while True:
            state = self.state()
            if condition(state):
                return state
            self.assertLess(time.monotonic(), end, state)
            time.sleep(0.05)

    def start(self, seconds):
        os.environ['FAKE_SECONDS'] = str(seconds)
        self.post('build', dry=False, accepted=self.post('plan')['warnings'])

    def workers(self):
        log = self.work / 'logs/worker.txt'
        self.until(lambda s: log.is_file() and b'\n' in log.read_bytes())
        pids = [int(log.read_text().split()[1]), self.server.session.children['build'].pid]
        self.assertTrue(all(map(lives, pids)))
        return pids

    @staticmethod
    def stages(state):
        return [s['state'] for s in state['stages']]


class Protection(Base):
    def test_only_with_token_and_from_our_page(self):
        origin = self.server.origin
        for method, path, body in (('GET', '/api/state', None), ('GET', '/api/setup', None), ('POST', '/api/check', {}), ('POST', '/api/quit', {})):
            self.assertEqual(self.raw(method, path, body, X_Token=None)[0].status, 401)
            self.assertEqual(self.raw(method, path, body, X_Token='x' * 43)[0].status, 401)
            self.assertEqual(self.raw(method, path, body, Origin='http://example.com')[0].status, 403)
            self.assertEqual(self.raw(method, path, body, Host='example.com')[0].status, 403)
        self.assertEqual(self.raw('GET', '/api/state', Origin=origin)[0].status, 200)
        self.assertEqual(self.raw('GET', '/', Host='example.com')[0].status, 403)
        self.assertEqual(self.server.server_address[0], '127.0.0.1')

    def test_headers_and_pages(self):
        answer, text = self.raw('GET', '/', X_Token=None)
        self.assertEqual((answer.status, text), (200, b'<p>page</p>'))
        self.assertIn("connect-src 'self'", answer.headers['Content-Security-Policy'])
        self.assertIsNone(answer.headers['Access-Control-Allow-Origin'])
        self.assertTrue(self.raw('GET', '/app.js')[0].headers['Content-Type'].startswith('text/javascript'))
        for path in ('/../secret.html', '/%2e%2e/secret.html', '/..\\secret.html', f'/{self.top}/secret.html', '/nothing.html'):
            self.assertEqual(self.raw('GET', path)[0].status, 404, path)

    def test_bad_requests(self):
        self.assertEqual(self.raw('POST', '/api/check', {}, Content_Type='text/plain')[0].status, 400)
        self.assertEqual(self.raw('POST', '/api/check', [])[0].status, 400)
        self.assertEqual(self.raw('POST', '/api/anything', {})[0].status, 404)

    def test_no_programs_by_text(self):
        other = str(self.top / 'other.exe')
        for name, value in (('python', other), ('deps', str(self.top)), ('nothing', other), ('work', 'relative'), ('work', 'D:\\a\nb'), ('work', ''),
                            ('variant', '8k'), ('jobs', 0), ('jobs', 'many'), ('package', 'yes')):
            self.post('setup', 409, values={name: value})
        self.post('choose', 409, first='nothing')
        self.server.session.chosen_in_dialog('python', other)
        self.post('setup', values={'python': other})
        self.assertIn('other.exe', self.server.session.settings.config_for_run().read_text(encoding='utf-8'))


class Work(Base):
    def test_notices(self):
        for what in (None, '..', 'C:\\Windows\\win.ini', ['notices'], 'notices'):       # the stand-in tool has no notices
            self.post('open-notices', 409, what=what)
        opened = []
        (self.top / 'tool' / 'README.md').write_text('how to')
        with unittest.mock.patch('server.os.startfile', opened.append):
            self.post('open-notices', what='readme')
        self.assertEqual(opened, [self.top / 'tool' / 'README.md'])

    def test_setup(self):
        before = (self.top / 'tool/rebuild5.toml').read_bytes()
        field = lambda setup, name: next(f for s in setup['sections'] for f in s['fields'] if f['name'] == name)
        setup = json.loads(self.raw('GET', '/api/setup')[1])
        self.assertEqual((setup['changed'], setup['wrong'], field(setup, 'keys')['found'], field(setup, 'game_dlc')['found']), (False, [], False, None))
        self.assertEqual((field(setup, 'variant')['kind'], sorted(field(setup, 'variant')['choices'])), ('choice', ['1080', '4k120']))
        setup = self.post('setup', values={'keys': str(self.top), 'variant': '4k120', 'jobs': '6', 'package': True})
        self.assertEqual((field(setup, 'keys')['value'], field(setup, 'keys')['found'], setup['changed']), (str(self.top), True, True))
        self.assertEqual((field(setup, 'jobs')['value'], self.state()['choice']['variant'], self.state()['choice']['package']), (6, '4k120', True))
        self.assertTrue(self.post('setup', values={'output': str(self.work / 'x')})['wrong'])          # the tool's own rule
        self.assertIn('neither inside the other', self.state()['plan']['problem'])
        self.assertEqual((self.top / 'tool/rebuild5.toml').read_bytes(), before)

    def test_check(self):
        self.post('check')
        check = self.until(lambda s: s['check']['over'])['check']
        self.assertEqual((check['failures'], check['warnings'], check['ok'], check['running']), (1, 1, 1, False))
        self.assertEqual([s['title'] for s in check['sections']], ['Look at the files', 'Make the folder'])

    def test_dry_run(self):
        self.post('build', dry=True)
        state = self.until(lambda s: s['build']['outcome'])
        self.assertEqual((self.stages(state), state['build']['outcome']['kind']), (['would run'] * 4, 'dry'))
        self.assertFalse(self.work.exists())

    def test_a_part(self):
        self.post('choose', whole=False, first='s50_runtime', last='s60_app')
        self.start(0.1)
        state = self.until(lambda s: s['build']['outcome'])
        self.assertEqual(self.stages(state), ['not in this run', 'done', 'done', 'not in this run'])

    def test_whole_run(self):
        self.start(0.3)
        state = self.until(lambda s: s['build']['outcome'])
        self.assertEqual((self.stages(state), state['build']['outcome']['kind']), (['done'] * 4, 'done'))
        result = state['result']
        self.assertEqual((result['app']['title_id'], result['other_variant'], result['places']), ('PPSA00000', False, ['app', 'install', 'output']))
        self.assertTrue(any(stage == 's10_inputs' and 'worker' in text for _, text, stage in state['log']['lines']))
        self.assertEqual(self.state(state['log']['next'])['log']['lines'], [])
        self.start(0.3)
        state = self.until(lambda s: s['build']['outcome'])
        self.assertEqual(self.stages(state), ['skipped'] * 4)
        self.post('setup', values={'variant': '4k120'})
        self.assertTrue(self.state()['result']['other_variant'])
        opened = []
        with unittest.mock.patch('server.os.startfile', opened.append):
            self.post('open-output', what='install')
            self.post('open-output', 409, what='package')
            self.post('open-output', 409, what=['output'])
        self.assertEqual(opened, [self.top / 'output/INSTALL.md'])
        self.post('setup', values={'work': str(self.top / 'empty')})
        self.assertEqual(self.stages(self.state()), ['not run'] * 4)
        self.post('setup', values={'work': str(self.work)})
        self.assertEqual(self.stages(self.state()), ['finished'] * 4)

    def test_package_only_when_wanted(self):
        self.assertEqual(self.state()['plan']['stages'], STAGES[:3])
        self.post('setup', values={'package': True})
        self.assertEqual(self.state()['plan']['stages'], STAGES)

    def test_time_left_and_look(self):
        self.post('look', dark=True)
        self.start(60)
        self.workers()
        state = self.state()
        state = self.until(lambda s: s['stages'][0]['percent'] == 25)
        usual = sum(s['minutes'] for s in state['stages']) * 60
        self.assertTrue(0.5 * usual < state['build']['left'] < usual, state['build'])
        self.assertEqual(state['window'], {'own': False, 'close_asked': 0, 'dark': True})
        self.assertTrue(self.server.session.building())

    def test_failure(self):
        os.environ['FAKE_FAIL'] = 's50_runtime'
        self.start(0.1)
        state = self.until(lambda s: s['build']['outcome'])
        self.assertEqual((self.stages(state), state['build']['outcome']['kind']), (['done', 'failed', 'waiting', 'waiting'], 'failed'))
        self.assertEqual(state['build']['outcome']['text'], '"Compile the runtime" failed: the disk is full')

    def test_refusals(self):
        self.post('setup', values={'output': str(self.work)})
        self.post('build', 409, dry=False)
        self.post('setup', values={'output': str(self.top / 'output')})
        self.post('choose', whole=False, first='s60_app', last='s10_inputs')
        self.post('build', 409, dry=False)
        (self.work / 'state').mkdir(parents=True)
        (self.work / 'logs').mkdir()
        (self.work / 'state/s10_inputs.json').write_text('{"started": "2026-01-02 00:00:00"}')
        (self.work / 'logs/rebuild5.log').write_text('another build')
        self.post('choose', whole=True)
        self.assertEqual(len(self.post('plan')['warnings']), 1)
        self.post('build', 409, dry=False)                          # the warning was not accepted
        self.assertFalse(self.state()['build']['running'])

    def test_stop_ends_only_our_processes(self):
        bystander = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)'], creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            self.start(60)
            pids = self.workers()
            self.post('setup', 409, values={'jobs': 2})
            self.post('choose', 409, whole=False)
            self.post('build', 409, dry=False)
            self.post('stop')
            state = self.until(lambda s: s['build']['outcome'])
            self.assertFalse(any(map(lives, pids)))
            self.assertIsNone(bystander.poll())
            self.assertEqual((self.stages(state), state['build']['outcome']['kind']), (['stopped', 'waiting', 'waiting', 'waiting'], 'stopped'))
            self.assertEqual(self.post('plan')['warnings'], [])         # what our own build wrote is no sign of another one
        finally:
            bystander.kill()
            bystander.wait()

    def test_quit_and_stop(self):
        self.start(60)
        pids = self.workers()
        self.post('quit', stop_build=True)
        time.sleep(1)
        self.assertFalse(any(map(lives, pids)))


class LeftRunning(Base):
    def test_left_running_then_stopped(self):
        self.start(60)
        pids = self.workers()
        self.close(stop_build=False)
        self.assertTrue(all(map(lives, pids)))
        self.open()
        self.until(lambda s: self.stages(s)[0] == 'running')
        self.assertTrue(self.server.session.children['build'].job)      # found by name
        self.post('stop')
        self.until(lambda s: s['build']['outcome'])
        self.assertFalse(any(map(lives, pids)))

    def test_finished_while_closed(self):
        self.start(0.5)
        pid = self.server.session.children['build'].pid
        self.close(stop_build=False)
        end = time.monotonic() + 30
        while lives(pid) and time.monotonic() < end:
            time.sleep(0.1)
        self.open()
        state = self.until(lambda s: s['build']['outcome'])
        self.assertEqual((self.stages(state), state['result']['app']['title_id']), (['done'] * 4, 'PPSA00000'))


if __name__ == '__main__':
    unittest.main()
