# SPDX-License-Identifier: GPL-3.0-or-later
"""One child process: started without a console, its output in a file that a thread follows, and stopped with all it started.

The output goes to a file and not to a pipe, so that a build can go on after the window is closed, and the window can
find it again later. Every child gets its own Windows job, which holds it and everything it starts. Stop ends that job
and nothing else. The child itself holds a handle to the job, so the job can be opened by name after a restart.
"""
import ctypes
import os
import subprocess
import threading
import time
import uuid
from ctypes import wintypes
from pathlib import Path

kernel = ctypes.WinDLL('kernel32', use_last_error=True)
ntdll = ctypes.WinDLL('ntdll')
for name, result, arguments in (
        ('OpenProcess', wintypes.HANDLE, (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)),
        ('CloseHandle', wintypes.BOOL, (wintypes.HANDLE,)),
        ('WaitForSingleObject', wintypes.DWORD, (wintypes.HANDLE, wintypes.DWORD)),
        ('GetExitCodeProcess', wintypes.BOOL, (wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD))),
        ('GetProcessTimes', wintypes.BOOL, (wintypes.HANDLE, *[ctypes.POINTER(wintypes.FILETIME)] * 4)),
        ('CreateJobObjectW', wintypes.HANDLE, (wintypes.LPVOID, wintypes.LPCWSTR)),
        ('OpenJobObjectW', wintypes.HANDLE, (wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR)),
        ('AssignProcessToJobObject', wintypes.BOOL, (wintypes.HANDLE, wintypes.HANDLE)),
        ('TerminateJobObject', wintypes.BOOL, (wintypes.HANDLE, wintypes.UINT)),
        ('GetCurrentProcess', wintypes.HANDLE, ()),
        ('DuplicateHandle', wintypes.BOOL, (wintypes.HANDLE, wintypes.HANDLE, wintypes.HANDLE, ctypes.POINTER(wintypes.HANDLE),
                                            wintypes.DWORD, wintypes.BOOL, wintypes.DWORD))):
    function = getattr(kernel, name)
    function.restype, function.argtypes = result, arguments
ntdll.NtResumeProcess.argtypes = (wintypes.HANDLE,)

ALL_ACCESS, JOB_ALL_ACCESS, SAME_ACCESS, SUSPENDED = 0x1FFFFF, 0x1F001F, 2, 4
STILL_RUNNING = 0x102


def _created(handle):
    times = [wintypes.FILETIME() for _ in range(4)]
    if not kernel.GetProcessTimes(handle, *map(ctypes.byref, times)):
        raise ctypes.WinError(ctypes.get_last_error())
    return times[0].dwHighDateTime << 32 | times[0].dwLowDateTime


def decode(raw):
    try:
        return raw.decode('utf-8')
    except UnicodeDecodeError:
        return raw.decode('mbcs', 'replace')


class Tail:
    """Whole lines that were added to a file since the last call."""

    def __init__(self, path, offset=0):
        self.path, self.offset, self.rest = Path(path), offset, b''

    def read(self, everything=False):
        try:
            with open(self.path, 'rb') as stream:
                stream.seek(self.offset)
                new = stream.read(1 << 20)
        except OSError:
            new = b''
        self.offset += len(new)
        *lines, self.rest = (self.rest + new).split(b'\n')
        if everything and not new and self.rest:
            lines, self.rest = [*lines, self.rest], b''
        return [decode(line).rstrip('\r') for line in lines]


class Child:
    """events: a queue that gets (self, 'line', text), (self, 'detail', (name, text)) and at the end (self, 'exit', code)."""

    def __init__(self, events):
        self.events, self.stopped, self.process, self.job, self.handle = events, False, None, None, None
        self.lock = threading.Lock()

    def start(self, arguments, output, cwd, details=None):
        """details: {name: file} of further logs to follow, from their present end."""
        self.output = Path(output)
        self.output.parent.mkdir(parents=True, exist_ok=True)
        self.details = {n: [str(f), os.path.getsize(f) if os.path.isfile(f) else 0] for n, f in (details or {}).items()}
        self.job_name = f'Local\\RebuildTool5-{uuid.uuid4().hex}'
        self.started = time.time()
        self.job = kernel.CreateJobObjectW(None, self.job_name)
        if not self.job:
            raise ctypes.WinError(ctypes.get_last_error())
        with open(self.output, 'wb') as stream:
            # suspended: it is in the job before it can start anything
            self.process = subprocess.Popen([str(a) for a in arguments], stdin=subprocess.DEVNULL, stdout=stream,
                                            stderr=subprocess.STDOUT, cwd=cwd, creationflags=subprocess.CREATE_NO_WINDOW | SUSPENDED)
        self.pid = self.process.pid
        self.handle = kernel.OpenProcess(ALL_ACCESS, False, self.pid)
        if not self.handle or not kernel.AssignProcessToJobObject(self.job, self.handle):
            error = ctypes.WinError(ctypes.get_last_error())
            self.process.kill()
            raise error
        kernel.DuplicateHandle(kernel.GetCurrentProcess(), self.job, self.handle, ctypes.byref(wintypes.HANDLE()), 0, False, SAME_ACCESS)
        self.created = _created(self.handle)
        ntdll.NtResumeProcess(self.handle)
        self._follow()
        return self

    def record(self):
        """What a later window needs to find this child again."""
        return {'pid': self.pid, 'created': self.created, 'job': self.job_name, 'output': str(self.output),
                'details': self.details, 'started': self.started}

    @classmethod
    def attach(cls, record, events, role):
        """Follows a child that an earlier window left running. If it is over, its output is still read; code None."""
        self = cls(events)
        self.role, self.lines = role, []            # before _follow: its thread sends events at once
        self.pid, self.created, self.job_name = record['pid'], record['created'], record['job']
        self.output, self.details, self.started = Path(record['output']), record['details'], record['started']
        self.handle = cls._find(record)
        if self.handle:
            self.job = kernel.OpenJobObjectW(JOB_ALL_ACCESS, False, self.job_name)
        self._follow()
        return self

    @staticmethod
    def _find(record):
        """A handle, only if the process with that number is still the one that was started and has not ended."""
        handle = kernel.OpenProcess(ALL_ACCESS, False, record['pid'])
        if handle and _created(handle) == record['created'] and kernel.WaitForSingleObject(handle, 0) == STILL_RUNNING:
            return handle
        if handle:
            kernel.CloseHandle(handle)
        return None

    @classmethod
    def alive(cls, record):
        handle = cls._find(record)
        if handle:
            kernel.CloseHandle(handle)
        return bool(handle)

    def _follow(self):
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()

    def _read(self):
        main = Tail(self.output)
        more = {name: Tail(*place) for name, place in self.details.items()}
        over = False
        while True:
            lines = main.read(over)
            for line in lines:
                self.events.put((self, 'line', line))
            count = len(lines)
            for name, tail in more.items():
                lines = tail.read(over)
                count += len(lines)
                for line in lines:
                    self.events.put((self, 'detail', (name, line)))
            if over and not count:
                break
            if not over:
                over = not self.handle or kernel.WaitForSingleObject(self.handle, 0 if count else 250) != STILL_RUNNING
        code = None
        if self.handle:
            value = wintypes.DWORD()
            kernel.GetExitCodeProcess(self.handle, ctypes.byref(value))
            code = value.value
        with self.lock:
            for handle in (self.handle, self.job):
                if handle:
                    kernel.CloseHandle(handle)
            self.handle = self.job = None
        if self.process:
            self.process.poll()
        self.events.put((self, 'exit', code))

    def stop(self):
        """Ends this child and everything it started, nothing else."""
        with self.lock:
            if not self.handle:
                return
            self.stopped = True
            if self.job and kernel.TerminateJobObject(self.job, 1):
                return
            # The handle is open, so Windows cannot have given the number to another process.
            subprocess.run(['taskkill', '/T', '/F', '/PID', str(self.pid)], capture_output=True, creationflags=subprocess.CREATE_NO_WINDOW)
