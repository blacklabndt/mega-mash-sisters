# SPDX-License-Identifier: GPL-3.0-or-later
"""app.py --selftest: drives the real window as a person would, but never builds anything.

tool    the real tool: every screen, the list of its stages and a check. Nothing is built and no settings are kept.
build   starting, following, stopping and closing, with the stand-in of the tests instead of the tool.
"""
import ctypes
import json
import os
import shutil
import struct
import tempfile
import time
import traceback
import zlib
from ctypes import wintypes
from pathlib import Path

HERE = Path(__file__).resolve().parent
H, I, U = wintypes.HANDLE, ctypes.c_int, wintypes.UINT
user, gdi = ctypes.WinDLL('user32'), ctypes.WinDLL('gdi32')
for function, result, arguments in (
        (user.GetWindowDC, H, (H,)), (user.ReleaseDC, I, (H, H)), (user.PrintWindow, I, (H, H, U)),
        (user.GetWindowRect, I, (H, ctypes.POINTER(wintypes.RECT))), (user.PostMessageW, I, (H, U, wintypes.WPARAM, wintypes.LPARAM)),
        (gdi.CreateCompatibleDC, H, (H,)), (gdi.CreateCompatibleBitmap, H, (H, I, I)), (gdi.SelectObject, H, (H, H)),
        (gdi.GetDIBits, I, (H, H, U, U, ctypes.c_void_p, ctypes.c_void_p, U)), (gdi.DeleteObject, I, (H,)), (gdi.DeleteDC, I, (H,))):
    function.restype, function.argtypes = result, arguments
WM_CLOSE = 0x10


def picture(handle, file):
    """Saves a window as PNG. Windows draws only this window for it, whatever lies over it."""
    box = wintypes.RECT()
    user.GetWindowRect(handle, ctypes.byref(box))
    width, height = box.right - box.left, box.bottom - box.top
    screen = user.GetWindowDC(handle)
    memory, bitmap = gdi.CreateCompatibleDC(screen), gdi.CreateCompatibleBitmap(screen, width, height)
    before = gdi.SelectObject(memory, bitmap)
    drawn = user.PrintWindow(handle, memory, 2)
    gdi.SelectObject(memory, before)
    header = ctypes.create_string_buffer(struct.pack('<IiiHHIIiiII', 40, width, -height, 1, 32, 0, 0, 0, 0, 0, 0), 64)
    pixels = ctypes.create_string_buffer(width * height * 4)
    lines = gdi.GetDIBits(memory, bitmap, 0, height, pixels, header, 0)
    gdi.DeleteObject(bitmap)
    gdi.DeleteDC(memory)
    user.ReleaseDC(handle, screen)
    if not drawn or lines != height:
        raise OSError('the window could not be captured')
    rgb = bytearray(width * height * 3)
    for color in range(3):
        rgb[color::3] = pixels.raw[2 - color::4]
    rows = b''.join(b'\0' + rgb[y * width * 3:(y + 1) * width * 3] for y in range(height))
    chunk = lambda kind, data: struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    file.parent.mkdir(parents=True, exist_ok=True)
    file.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
                     + chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))


def dialogs_of_windows():
    """Our own open Windows dialogs."""
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def look(handle, _):
        owner, name = wintypes.DWORD(), ctypes.create_unicode_buffer(32)
        user.GetWindowThreadProcessId(wintypes.HWND(handle), ctypes.byref(owner))
        user.GetClassNameW(wintypes.HWND(handle), name, 32)
        if owner.value == os.getpid() and name.value == '#32770' and user.IsWindowVisible(wintypes.HWND(handle)):
            found.append(handle)
        return True
    user.EnumWindows(look, 0)
    return found


class Driver:
    def __init__(self, folder):
        self.folder, self.failures = folder, 0

    def expect(self, what, true):
        self.failures += not true
        print(f'{"ok  " if true else "FAIL"} {what}', flush=True)

    def js(self, script):
        return self.window.window.run_js(f'(() => {{ {script} }})()')

    def until(self, what, condition, seconds=20):
        end = time.monotonic() + seconds
        while not (value := condition()):
            if time.monotonic() > end:
                raise TimeoutError(f'{what}: not after {seconds} s. The page: {self.js("return document.body.innerText")}')
            time.sleep(0.05)
        return value

    def text(self, place):
        return self.js(f'return document.querySelector({json.dumps(place)})?.innerText ?? ""')

    def click(self, name, inside='body'):
        script = (f'const b = [...document.querySelectorAll({json.dumps(inside + " button")})].find(b => !b.disabled && '
                  f'[b.innerText.trim(), b.getAttribute("aria-label")].includes({json.dumps(name)})); b?.click(); return !!b')
        self.until(f'button {name}', lambda: self.js(script))

    def press(self, key):
        self.js(f'document.body.dispatchEvent(new KeyboardEvent("keydown", {{key: {json.dumps(key)}, ctrlKey: true, bubbles: true}}))')

    def screen(self, number, name):
        self.press(str(number))
        self.until(name, lambda: self.text('h1') == name)

    def shot(self, name):
        if self.folder:
            time.sleep(0.5)
            picture(self.window.handle, self.folder / f'{name}.png')

    def resize(self, width, height):
        """On a smaller screen the page is made smaller instead, so that it has the room of a window of this size."""
        from System import Action
        self.window.window.resize(width, height)
        view = self.window.window.native.browser.webview
        form = self.window.window.native
        view.Invoke(Action(lambda: setattr(view, 'ZoomFactor', min(1.0, form.Width / form._scale / width))))
        time.sleep(1)

    def fits(self, name):
        """Nothing is wider than its pane."""
        wide = self.js('return [document.documentElement, ...document.querySelectorAll("main, main *")].filter(e => e.scrollWidth > e.clientWidth + 1 && e.clientWidth > 40 '
                       '&& getComputedStyle(e).display !== "inline" && getComputedStyle(e).textOverflow !== "ellipsis" && e.tagName !== "INPUT" '
                       '&& e.tagName !== "SELECT" && !e.classList.contains("sr-only")).map(e => e.tagName + "." + e.className).slice(0, 3)')
        self.expect(f'{name}: everything fits {wide or ""}', not wide)

    def drive(self, window):
        self.window = window
        try:
            self.until('the first screen', lambda: self.text('h1'), 60)
            self.steps()
        except Exception:
            traceback.print_exc()
            self.failures += 1
        finally:
            if not window.gone:
                window.server.end(True)


class Tool(Driver):
    """The real tool."""

    def steps(self):
        session = self.window.session
        self.until('the settings', lambda: self.js('return document.querySelectorAll("main li").length'))
        self.until('the options of the tool', lambda: session.stages, 60)
        self.expect(f'stages from the tool: {", ".join(session.stages)}', True)
        self.expect(f'{self.js("return document.querySelectorAll(`main li`).length")} settings', True)
        self.shot('1-setup')
        self.fits('Setup')
        self.click('Browse for Folder with your DLC')
        dialog = self.until('the folder dialog', dialogs_of_windows)[0]
        self.expect('the folder dialog of Windows opens', True)
        time.sleep(0.5)
        user.PostMessageW(dialog, WM_CLOSE, 0, 0)
        self.until('the end of the dialog', lambda: not dialogs_of_windows())
        self.expect('cancelling it changes nothing', not session.settings.changes)
        self.screen(2, 'Check')
        self.press('Enter')
        self.until('a running check', lambda: self.text('#verdict') == 'Checking the results')
        slowest = 0
        while self.text('#verdict') == 'Checking the results':
            start = time.monotonic()
            self.js('return 1')
            slowest = max(slowest, time.monotonic() - start)
            time.sleep(0.05)
        self.expect(f'check: {self.text("#verdict")}, {self.text("#verdict + p")}', session.check['over'] and 'fine' in self.text('#verdict + p'))
        self.expect(f'the page kept answering, slowest {slowest * 1000:.0f} ms', slowest < 1)
        self.shot('2-check')
        self.fits('Check')
        self.screen(3, 'Build')
        self.expect('the stages are shown with their titles', all(t[1:] in self.text('main') for t in session.titles.values()))
        self.shot('3-build')
        self.fits('Build')
        self.js('document.querySelector("#package").click()')
        self.until('the package switched on', lambda: session.settings.values().get('package') is True)
        self.shot('3-build-package')
        self.fits('Build with a package')
        self.js('document.querySelector("header [role=switch]").click()')
        self.screen(4, 'Result')
        self.shot('5-result')
        self.fits('Result')
        self.screen(5, 'Credits')
        self.expect(f'credits: {self.js("return document.querySelectorAll(`main li`).length")} entries', 'OpenSmash' in self.text('main'))
        self.shot('5-credits')
        self.fits('Credits')
        self.screen(4, 'Result')
        before = self.js('return document.documentElement.classList.contains("dark")')
        self.js('document.querySelector("[data-testid=dark-theme-toggle]").click()')
        self.until('the other look', lambda: self.js('return document.documentElement.classList.contains("dark")') != before
                   and session.settings.memory.get('dark') is (not before))
        self.shot('6-result-other-look')
        for number, name in enumerate(('Setup', 'Check', 'Build'), 1):
            self.screen(number, name)
            self.shot(f'{6 + number}-{name.lower()}-other-look')
        self.expect('light and dark', True)
        others = self.js('return performance.getEntriesByType("resource").map(e => e.name).filter(n => !n.startsWith(location.origin + "/"))')
        self.expect(f'the page loads nothing from elsewhere {others or ""}', others == [])
        self.expect('the font is loaded', self.js('return document.fonts.check("14px \'Public Sans Variable\'")'))
        self.expect('the token is not in the address', self.js('return location.hash') == '')
        for size in ((1180, 780), (1000, 600), (560, 700)):
            self.resize(*size)
            for number, name in enumerate(('Setup', 'Check', 'Build', 'Result', 'Credits'), 1):
                self.screen(number, name)
                self.fits(f'{name} at {self.js("return innerWidth + `x` + innerHeight")}')
                self.shot(f'size-{size[0]}-{name.lower()}')


class Build(Driver):
    """The stand-in: stages that only sleep."""

    def running(self, session):
        self.click('Start build', 'header')
        self.until('the question', lambda: 'Start the build?' in self.text('[role=dialog]'))
        self.shot('build-1-question')
        self.click('Start build', '[role=dialog]')
        self.until('the first stage', lambda: self.text('#now') == 'Look at the files, stage 1 of 4')
        return session.children['build']

    def steps(self):
        from child import Child
        session = self.window.session
        self.until('the options of the tool', lambda: session.stages, 60)
        self.screen(3, 'Build')
        child = self.running(session)
        record = child.record()
        self.until('the time left', lambda: 'left' in self.text('main'))
        self.until('the log', lambda: 'worker' in self.text('main'))
        self.expect(f'running: {self.js("return document.querySelector(`#now + p`).innerText")}', True)
        self.shot('build-2-running')
        self.fits('Build')
        user.PostMessageW(self.window.handle, WM_CLOSE, 0, 0)
        self.until('the question', lambda: 'A build is still running' in self.text('[role=dialog]'))
        self.shot('build-3-closing')
        self.click('Keep window open')
        self.until('no question', lambda: not self.text('[role=dialog]'))
        self.expect('closing asks first, and the build goes on', Child.alive(record))
        self.press('.')
        self.until('the question', lambda: 'Stop the build?' in self.text('[role=dialog]'))
        self.click('Stop build', '[role=dialog]')
        self.until('the end', lambda: self.text('#outcome').startswith('Stopped'))
        self.expect('Stop ends the build', not Child.alive(record))
        self.shot('build-4-stopped')
        self.left = self.running(session)
        user.PostMessageW(self.window.handle, WM_CLOSE, 0, 0)
        self.click('Leave running and close')
        end = time.monotonic() + 20
        while not self.window.gone and time.monotonic() < end:
            time.sleep(0.05)
        self.expect('the window closes', self.window.gone)


def run(what, folder):
    import app
    problem = app.no_window()
    if problem:
        print(f'FAIL no window: {problem}')
        return 1
    memory, driver = Path(tempfile.mkdtemp(prefix='rebuild5-gui-')), None
    try:
        if what == 'tool':
            driver = Tool(folder)
            app.in_window(HERE.parent, memory / 'data', driver.drive)
        else:
            tool = memory / 'tool'
            tool.mkdir()
            shutil.copyfile(HERE / 'tests/fake/rebuild5.py', tool / 'rebuild5.py')
            (tool / 'rebuild5.toml').write_text(f"[folders]\nwork = '{memory}\\work'\noutput = '{memory}\\output'\n", encoding='utf-8')
            os.environ['FAKE_SECONDS'] = '60'
            driver = Build(folder)
            app.in_window(tool, memory / 'data', driver.drive)
            left = getattr(driver, 'left', None)
            if left:
                driver.expect('the build that was left running still runs', bool(left.handle))
                left.stop()
                left.thread.join(10)
                driver.expect('and is ended again by this test', not left.thread.is_alive())
    finally:
        shutil.rmtree(memory, ignore_errors=True)
    print('SELF-TEST FAILED' if driver.failures else 'SELF-TEST PASSED')
    return 1 if driver.failures else 0
