# SPDX-License-Identifier: GPL-3.0-or-later
"""What the shader stages (s70 to s76) share: places, records, running programs, and the forms of names and files.

Everything here is made from the person's own game on the person's own computer. None of it belongs in a release.
"""
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import time
from pathlib import Path

from common import Problem

HERE = Path(__file__).resolve().parent

PACK_NAME, SCENES_NAME = 'shadercache-pacing.pak', 'shadercache-scenes.bin'

# What 13.0.5 gave where these stages come from. Other numbers are reported, they are not an error by themselves.
EXPECTED = {'programs': 30473, 'usable programs': 30466, 'shaders wanted': 68018, 'left out': 6,
            'pack entries': 68012, 'pack bytes': 1_900_000_000}

# The sources that decide a shader's name and code. If one changes, the shaders are made again, in a new folder.
DECIDING = ('tools/shaderaot.c', 'runtime/gpu_shader.c', 'runtime/gpu_shader.h', 'runtime/gpu_shader_cache.h', 'runtime/host.h')
MODULES = ('main', 'sdk', 'subsdk0')

HEADER, ENTRY = struct.Struct('<8sII'), struct.Struct('<QQII')
SHADER = re.compile(r'v1002_([vp])s_([0-9a-f]{16})_([0-9a-f]{8})_([0-9a-f]{16})\.dxbc')
HIDDEN = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
QUIET = HIDDEN | getattr(subprocess, 'BELOW_NORMAL_PRIORITY_CLASS', 0)


# ---- places -------------------------------------------------------------------------------------------
def setting(cfg, *names, default=None):
    """The first of these settings that is there and not empty."""
    for name in names:
        value = getattr(cfg, name, None)
        if value not in (None, ''):
            return value
    return default


class Places:
    def __init__(self, cfg):
        self.work, self.output = Path(cfg.work), Path(cfg.output)
        self.tree, self.dump = Path(cfg.source_tree), Path(cfg.game_tree) / 'dump'
        self.modules = self.dump / 'modules'
        self.romfs = self.modules / 'romfs.cfg'
        self.shaders = self.work / 'shaders'
        self.tools, self.logs, self.own = (self.shaders / n for n in ('tools', 'console-logs', 'console-cache'))
        self.programs, self.keys = self.shaders / 'programs.pack', self.shaders / 'keys.txt'
        self.outcomes, self.extra = self.shaders / 'outcomes.txt', self.shaders / 'extra.txt'
        self.console_data = self.output / 'console-data'
        self.pack, self.scenes = self.console_data / PACK_NAME, self.console_data / SCENES_NAME

    def images(self):
        return [self.modules / f'{name}.reloc.bin' for name in MODULES]

    def tool(self, name):
        return self.tools / f'{name}.exe'

    def record(self, stage):
        return self.shaders / 'records' / f'{stage}.json'

    def deciding(self):
        return [self.tree / name for name in DECIDING]

    def cache(self):
        """The folder of the finished shaders, one for each state of the deciding sources."""
        return self.shaders / f'cache-{digest_of(self.deciding())[:8]}'


def jobs(cfg):
    return max(1, int(setting(cfg, 'jobs', default=4)))


def game_python(cfg):
    """A Python with Cryptodome (package pycryptodomex): the source tree's nca.py imports it at its start."""
    return str(setting(cfg, 'game_python', 'python', default=sys.executable))


def python_problem(cfg):
    """None, or why that Python cannot read the game's data."""
    test = ('import sys\nimport Cryptodome.Cipher.AES\n'
            'try:\n import compression.zstd\nexcept ImportError:\n import zstandard\n')
    python = game_python(cfg)
    try:
        done = subprocess.run([python, '-B', '-c', test], capture_output=True, text=True, creationflags=HIDDEN, timeout=60)
    except (OSError, subprocess.TimeoutExpired) as error:
        return f'the Python for the game files cannot be started: {type(error).__name__}'
    if done.returncode:
        reason = (done.stderr.strip().splitlines() or ['no message'])[-1]
        return (f'the Python for the game files lacks a package ({reason}). '
                'Install it there with: python -m pip install pycryptodomex (and zstandard, if it is older than 3.14)')
    return None


# ---- records: what a finished stage was made from ---------------------------------------------------------
def digest_of(files):
    whole = hashlib.sha256()
    for file in files:
        whole.update(hashlib.sha256(Path(file).read_bytes()).digest())
    return whole.hexdigest()


def state_of(files):
    """Name, size and time of each file: enough to see that an earlier stage ran again. The path is not kept."""
    found = {}
    for file in map(Path, files):
        info = file.stat()
        found[file.name] = [info.st_size, info.st_mtime_ns]
    return found


def write_record(path, made_from, **facts):
    path.parent.mkdir(parents=True, exist_ok=True)
    partial = path.with_suffix('.partial')
    partial.write_text(json.dumps({'made_from': state_of(made_from), **facts}, indent=1), encoding='utf-8')
    os.replace(partial, path)


def read_record(path):
    try:
        return json.loads(path.read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None


def record_problems(path, made_from, outputs):
    """Problems of a stage's outputs, as check() returns them."""
    missing = [f'{Path(o).name} is missing' for o in outputs if not Path(o).exists()]
    if missing:
        return missing
    record = read_record(path)
    if not record:
        return ['the stage did not finish']
    gone = [f'{Path(f).name}, which it is made from, is missing' for f in made_from if not Path(f).is_file()]
    if gone:
        return gone
    if record['made_from'] != state_of(made_from):
        return ['it was made from other files than the present ones']
    sizes = record.get('sizes', {})
    return [f'{Path(o).name} does not have the size it was written with' for o in outputs
            if Path(o).name in sizes and Path(o).stat().st_size != sizes[Path(o).name]]


def sizes(*files):
    return {Path(f).name: Path(f).stat().st_size for f in files}


def need(files):
    missing = [Path(f) for f in files if not Path(f).is_file()]
    if missing:
        raise Problem(f'{missing[0].name} is missing; run the stage before this one ({len(missing)} files missing)')


def need_space(folder, size):
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    import shutil
    free = shutil.disk_usage(folder).free
    if free < size:
        raise Problem(f'only {free / 1e9:.1f} GB are free where {folder.name} is, and this stage needs {size / 1e9:.1f} GB')


# ---- programs -----------------------------------------------------------------------------------------------
def run_logged(command, log, cwd=None, env=None, output=None):
    """Runs one program. Its lines go to the log; with output, its standard output goes to that file instead."""
    began = time.monotonic()
    command = [str(c) for c in command]
    target = open(output, 'wb') if output else subprocess.PIPE
    try:
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=target, stderr=subprocess.PIPE if output else subprocess.STDOUT,
                                   cwd=cwd, env=env, creationflags=HIDDEN)
        for raw in process.stderr if output else process.stdout:
            line = raw.decode('utf-8', 'replace').rstrip()
            if line:
                log(line)
        code = process.wait()
    finally:
        if output:
            target.close()
    if code:
        raise Problem(f'{Path(command[0]).name} ended with exit code {code}; the lines above say why')
    return time.monotonic() - began


def find_vcvars(cfg):
    """vcvars64.bat: the setting, else what Microsoft's own finder says. None if there is none."""
    given = setting(cfg, 'vcvars')
    if given:
        return Path(given) if Path(given).is_file() else None
    finder = Path(os.environ.get('ProgramFiles(x86)', '')) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    if not finder.is_file():
        return None
    text = subprocess.run([str(finder), '-latest', '-products', '*', '-find', r'VC\Auxiliary\Build\vcvars64.bat', '-utf8'], capture_output=True,
                          creationflags=HIDDEN).stdout.decode('utf-8', 'replace')
    return next((Path(line) for line in text.splitlines() if Path(line).is_file()), None)


def build_environment(vcvars):
    """The variables that Microsoft's vcvars64.bat sets."""
    text = subprocess.run(f'cmd /d /s /c ""{vcvars}" >nul && set"', capture_output=True, text=True, creationflags=HIDDEN)
    if text.returncode:
        raise Problem('vcvars64.bat of the Visual Studio Build Tools did not run; check its path in the settings')
    env = dict(os.environ)
    env.update(line.split('=', 1) for line in text.stdout.splitlines() if '=' in line[1:])
    return env


# ---- names and files -----------------------------------------------------------------------------------------
SCALE, PRIME, MASK64 = 0x7273636C30303031, 1099511628211, 2 ** 64 - 1
LOGGED = re.compile(r'(v1002_[a-z]s_[0-9a-f]{16}_[0-9a-f]{8}_[0-9a-f]{16}\.dxbc): not in the shader cache')


def scaled(value):
    return ((value ^ SCALE) * PRIME) & MASK64


def name_hash(name):
    """FNV-1a as the runtime's pack_open looks names up."""
    h = 1469598103934665603
    for b in name.encode('ascii'):
        h = ((h ^ b) * PRIME) & MASK64
    return h


def split_name(name):
    """(kind, code, mask, tables) of v1002_ps_<code>_<mask>_<tables>.dxbc"""
    _, kind, code, mask, tables = name[:-5].split('_')
    return kind, int(code, 16), mask, tables


def logged_names(folder):
    """Shaders that logs of the person's own console say were not in the pack. The folder may be empty or missing."""
    names = {}
    for file in sorted(Path(folder).glob('*.log')) if Path(folder).is_dir() else ():
        names.update(dict.fromkeys(LOGGED.findall(file.read_text(encoding='utf-8', errors='replace'))))
    return list(names)


def key_rows(text):
    """The lines of keys.exe, see shaders/keys.c: index, kind, length, size, state, old name, name, mask, tables, hash, pairs."""
    return [line.split() for line in text.splitlines() if line]


def wanted(rows, names=()):
    """{tool: set of keys}. A pixel program is compiled once for each set of vertex outputs that it can be drawn with: those of
    the vertex programs in its files, and those of the given names. A program whose name depends on the translator's newest
    rule is made under its older name too (tool aot-plain)."""
    seen = {}
    for name in names:
        kind, code, mask, _ = split_name(name)
        if kind == 'ps':
            seen.setdefault(code, set()).add(mask)
    outputs = {r[0]: r[7] for r in rows if r[1] == 'vs' and r[4] == 'ok'}
    found = {'aot': set(), 'aot-plain': set()}
    for r in rows:
        if r[4] != 'ok':
            continue
        plain, now, raw = (int(r[i], 16) for i in (5, 6, 9))
        if r[1] == 'vs':
            masks = {None}
        else:
            masks = {outputs[p] for p in r[10].split(',') if p in outputs} or {r[7]}
            for h in (raw, scaled(raw), plain, now):
                masks |= seen.get(h, set())
        for mask in masks:
            tail = '' if mask is None else f' {mask}'
            found['aot'].add(f'{r[1]} {now:016x}{tail}')
            if plain != now:
                found['aot-plain'].add(f'{r[1]} {plain:016x}{tail}')
    return found


def whole(data):
    """A complete DXBC container: its own size field is right and its parts fit."""
    if len(data) < 32 or data[:4] != b'DXBC' or struct.unpack_from('<I', data, 24)[0] != len(data):
        return False
    count = struct.unpack_from('<I', data, 28)[0]
    if 32 + 4 * count > len(data):
        return False
    return all(a + 8 <= len(data) and a + 8 + struct.unpack_from('<I', data, a + 4)[0] <= len(data)
               for a in struct.unpack_from(f'<{count}I', data, 32))


def pack_problem(path):
    """None, or what is wrong with a shader pack's header and table. The shaders themselves are not read."""
    size = Path(path).stat().st_size
    with open(path, 'rb') as f:
        head = f.read(HEADER.size)
        if len(head) < HEADER.size:
            return 'the pack is cut off'
        magic, version, count = HEADER.unpack(head)
        if (magic, version) != (b'SSBUDXBC', 1) or not count:
            return 'this is not a shader pack'
        table = f.read(ENTRY.size * count)
    if len(table) != ENTRY.size * count:
        return 'the pack is cut off'
    last, end = -1, HEADER.size + ENTRY.size * count
    for name, offset, length, _ in ENTRY.iter_unpack(table):
        if name <= last or offset != end:
            return 'the table of the pack is damaged'
        last, end = name, offset + length
    return None if end == size else 'the pack is cut off or has something after its end'
