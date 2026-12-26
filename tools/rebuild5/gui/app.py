# SPDX-License-Identifier: GPL-3.0-or-later
"""The window of the rebuild tool. Rebuild Tool.cmd starts it.

python app.py                 opens the window; if it is open already, brings it to the front
python app.py --browser       shows the same in the browser. This also happens if Windows has no WebView2 or Python no pywebview
python app.py --selftest      tries the window with calls that build nothing, see selftest.py
"""
import argparse
import ctypes
import os
import sys
import threading
import time
from ctypes import wintypes
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import icon
from core import Session
from server import Server, in_browser, running_already, write_note

TITLE = 'Mega Mash Sisters'
SIZE, SMALLEST = (1180, 920), (560, 480)
# WebView2 is Microsoft Edge without its window. These keep it from calling anyone but our own server.
QUIET_EDGE = ('--no-proxy-server --host-resolver-rules="MAP * ~NOTFOUND, EXCLUDE 127.0.0.1" --disable-background-networking '
              '--disable-component-update --disable-sync --no-pings')
user = ctypes.WinDLL('user32')
user.MessageBoxW.argtypes = (wintypes.HWND, wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.UINT)
dwm = ctypes.WinDLL('dwmapi')
dwm.DwmSetWindowAttribute.argtypes = (wintypes.HWND, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD)


def no_window():
    """Why there can be no window of our own, or None."""
    try:
        import webview  # noqa: F401
        from webview.platforms import winforms
    except Exception as error:                  # whatever is missing: the browser can still show it
        return f'{type(error).__name__}: {error}'
    return None if winforms.renderer == 'edgechromium' else 'WebView2 is not installed'


class Window:
    """Our own window. It has what server.Dialogs has for the browser."""

    def __init__(self, session):
        self.session, self.server, self.window, self.gone = session, None, None, False
        self.dialog = threading.Lock()

    def open(self, server):
        import webview
        self.server = server
        user.SetProcessDPIAware()
        place = self._place()
        self.window = webview.create_window(TITLE, server.address, text_select=True, **place,
                                            background_color='#0f172a' if self.session.settings.memory.get('dark') else '#ffffff')
        self.window.events.closing += self._closing
        self.window.events.shown += lambda: self.look(self.session.settings.memory.get('dark'))
        threading.Thread(target=self._end_with_server, daemon=True).start()

    # ---- size and position, in points of 1/96 inch
    def _place(self):
        scale = user.GetDpiForSystem() / 96
        left, top, width, height = (user.GetSystemMetrics(n) / scale for n in (76, 77, 78, 79))         # all screens together
        area = wintypes.RECT()
        user.SystemParametersInfoW(48, 0, ctypes.byref(area), 0)                                        # the main one without the taskbar
        room = (area.right - area.left) / scale, (area.bottom - area.top) / scale
        smallest = tuple(int(min(a, b)) for a, b in zip(SMALLEST, room))
        place = {'min_size': smallest, 'width': int(min(SIZE[0], room[0])), 'height': int(min(SIZE[1], room[1]))}
        try:
            x, y, w, h = map(int, self.session.settings.memory['place'])
        except (KeyError, TypeError, ValueError):
            return place
        place.update(width=int(max(smallest[0], min(w, width))), height=int(max(smallest[1], min(h, height))),
                     maximized=self.session.settings.memory.get('maximized') is True)
        if left <= x + w / 2 <= left + width and top <= y + 10 <= top + height - 40:                    # its title bar can be reached
            place.update(x=x, y=y)
        return place

    def _remember_place(self):
        form = self.window.native
        state = int(form.WindowState)                       # 0 normal, 1 minimized, 2 maximized
        box, scale = form.Bounds if state == 0 else form.RestoreBounds, form._scale
        self.session.remember(place=[round(n / scale) for n in (box.X, box.Y, box.Width, box.Height)], maximized=state == 2)

    # ---- the end
    def _closing(self):
        """Runs in the thread of the window. False keeps it open."""
        if not self.server.ended.is_set() and self.session.building():
            if time.monotonic() - self.server.asked < 5:    # the page is alive: it asks
                self.session.window['close_asked'] += 1
                if int(self.window.native.WindowState) == 1:
                    self.window.native.WindowState = type(self.window.native.WindowState)(0)
                return False
            answer = user.MessageBoxW(self.handle, 'A build is still running. Stop it?\n\nYes: stop the build and close.\n'
                                      'No: leave it running and close.', TITLE, 0x33)
            if answer not in (6, 7):
                return False
            self.server.end(answer == 6)
        self.gone = True
        self._remember_place()
        if not self.server.ended.is_set():
            self.server.end(False)

    def _end_with_server(self):
        self.server.ended.wait()
        time.sleep(0.2)                                     # the page gets its answer first
        if not self.gone:
            self.window.destroy()

    # ---- what the page asks for
    @property
    def handle(self):
        return self.window.native.Handle.ToInt64()

    def look(self, dark):
        if dark is not None:
            dwm.DwmSetWindowAttribute(self.handle, 20, ctypes.byref(ctypes.c_int(dark)), 4)            # the title bar
    def show(self):
        if user.IsIconic(wintypes.HWND(self.handle)):
            self.window.restore()
        self.window.show()
        user.SetForegroundWindow(wintypes.HWND(self.handle))
        return True

    def ask(self, title, folder, start):
        from webview import FileDialog
        from core import Refused
        if not self.dialog.acquire(blocking=False):
            raise Refused('A dialog is open already.')
        try:
            begin = next((str(p) for p in (Path(start or '?'), *Path(start or '?').parents) if p.is_absolute() and p.is_dir()), '')
            chosen = self.window.create_file_dialog(FileDialog.FOLDER if folder else FileDialog.OPEN, directory=begin)
            return str(Path(chosen[0])) if chosen else ''
        finally:
            self.dialog.release()

    def close(self):
        pass                                                # a dialog closes with the window


def in_window(tool, data, drive=None):
    """drive(window): called in a thread of its own once the window is open, for the self-test."""
    import webview
    ctypes.windll.shell32.SetCurrentProcessExplicitAppUserModelID('RebuildTool5')        # its own button in the taskbar
    os.environ['WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS'] = QUIET_EDGE
    session = Session(tool, data)
    session.window['own'] = True
    window = Window(session)
    server = Server(session, windows=window)
    note = write_note(server, data)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    picture = data / 'icon.ico'
    if not picture.is_file():
        icon.make(picture)
    try:
        window.open(server)
        webview.start(drive, (window,) if drive else None, gui='edgechromium', debug=False, private_mode=True, icon=str(picture))
    finally:
        note.unlink(missing_ok=True)
        if not server.ended.is_set():
            server.end(False)
    return window


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--browser', action='store_true', help='show it in the browser')
    parser.add_argument('--selftest', choices=('tool', 'build'), nargs='?', const='tool',
                        help='tool: the real tool, nothing is built. build: building, stopping and closing with a stand-in')
    parser.add_argument('--screenshots', type=Path, help='--selftest: save pictures of the window in this folder')
    args = parser.parse_args()
    if args.selftest:
        import selftest
        return selftest.run(args.selftest, args.screenshots)
    tool, data = HERE.parent, HERE / 'data'
    address, shown = running_already(data)
    if address:
        if not shown:
            os.startfile(address)
    elif args.browser or no_window():
        in_browser(tool, data)
    else:
        in_window(tool, data)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
