# SPDX-License-Identifier: GPL-3.0-or-later
"""Shows one Windows dialog to choose a folder or file, for server.py. Question on stdin, answer on stdout, both JSON."""
import ctypes
import json
import sys
import tkinter as tk
from pathlib import Path
from tkinter import filedialog

ctypes.windll.shcore.SetProcessDpiAwareness(1)
question = json.load(sys.stdin.buffer)
start = Path(question['start'] or '.')
folder = next((p for p in (start, *start.parents) if p.is_dir()), None)
window = tk.Tk()
window.withdraw()
window.attributes('-topmost', True)         # in front of the browser
options = {'parent': window, 'title': question['title'], 'initialdir': str(folder) if folder else None}
chosen = filedialog.askdirectory(mustexist=False, **options) if question['folder'] else filedialog.askopenfilename(**options)
sys.stdout.buffer.write(json.dumps(str(Path(chosen)) if chosen else '').encode())
