# SPDX-License-Identifier: GPL-3.0-or-later
"""What every stage of rebuild5 shares: the configuration, the places in the work folder, running a program, times, the size limit.

A stage is a module stages/sNN_name.py with
    NAME                    a few words for the list
    OPTIONS (optional)      names of options whose change makes the stage run again, for example ('data_folder',)
    inputs(cfg), outputs(cfg)   lists of paths; a folder counts with every file in it
    run(cfg, log)           does the work; log takes one line. With cfg.dry_run it only says what it would do
    check(cfg)              list of problems; empty = the outputs are there and valid. A text that starts with 'warning: ' does not count

Places in the work folder that more than one stage uses:
    cfg.source_tree         work/source         the port's source at the pinned commit (s45). get_source() in s45 makes it
    cfg.game_tree           work/source         the same tree: tools/build_game.py unpacks into its dump/, tools/recomp.py writes its build/
    cfg.objects             work/objects        main/, sdk/, subsdk0/ and nro-pic/<module>/ of the game's code
    cfg.main_objects        work/objects        the folder that has the main/ to link (compiled with RT_EXACT_NAN=0, see link_inputs in s55)
    cfg.sharing             work/sharing        batch01 ... batch19
    cfg.runtime             work/runtime        s50
    cfg.external            work/external       the public sources and tools that s46 gets
    cfg.library_folder      work/libraries      s47
    cfg.link_folder         work/link           s55
    cfg.app                 output/<title_id>   s60
Each of them can be named in the toml under [places], which is meant for tests and for taking up earlier work.
"""
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import time
import tomllib
from pathlib import Path

HERE = Path(__file__).resolve().parent
LOAD_LIMIT = 1_108_651_946          # bytes to load of the largest program that is known to start on the console. A build must stay under it
SKIP = {'.git', '__pycache__'}

# Every key of the toml, by table: (name, kind, default). A key without a default (None) is only asked for by the stage that needs it.
KEYS = {
    'game': [('game_base', 'path', None), ('game_update', 'path', None), ('game_dlc', 'path', None), ('keys', 'path', None),
             ('firmware', 'path', None)],
    'folders': [('work', 'path', None), ('output', 'path', None)],
    'port': [('port_source', 'path', None), ('port_url', 'text', ''), ('port_commit', 'text', '')],
    'tools': [('python', 'path', sys.executable), ('git', 'path', 'git'), ('deps', 'path', None), ('downloads', 'path', None),
              ('dxvk', 'path', None), ('fsr_sdk', 'path', None), ('package_tool', 'path', None),
              ('package_keys', 'path', None), ('game_python', 'path', None), ('vcvars', 'path', None), ('clang_cl', 'path', None)],
    'options': [('verify_inputs', 'switch', True), ('jobs', 'number', 4), ('dry_run', 'switch', False),
                ('title_id', 'text', 'PPSA99289'), ('title_name', 'text', 'OpenSmash 13.0.5 boot test'), ('icon', 'path', None),
                ('data_folder', 'text', '/data/SSBU-OS5'), ('package', 'switch', False), ('package_full', 'switch', True),
                ('package_keep_free', 'number', 10)],
    'places': [('source_tree', 'path', None), ('game_tree', 'path', None), ('objects', 'path', None), ('main_objects', 'path', None),
               ('sharing', 'path', None), ('runtime', 'path', None)],
}


class Problem(Exception):
    """A stage cannot go on. The text is for the person, in one line."""


class Config:
    """The toml as an object: cfg.work, cfg.title_id ... Tables only group the keys; a key of another table or an unknown key is an attribute too."""

    def __init__(self, file, **changes):
        self.file = Path(file).resolve()
        if not self.file.is_file():
            raise Problem(f'{self.file} is missing. Copy rebuild5.toml.example to rebuild5.toml and fill in your paths')
        try:
            data = tomllib.loads(self.file.read_text(encoding='utf-8-sig'))
        except tomllib.TOMLDecodeError as error:
            raise Problem(f'{self.file.name} cannot be read: {error}. Paths go between single quotes') from None
        flat = {}
        for name, value in data.items():
            flat.update(value if isinstance(value, dict) else {name: value})
        flat.update(changes)
        kinds = {name: kind for table in KEYS.values() for name, kind, _ in table}
        for table in KEYS.values():
            for name, kind, default in table:
                flat.setdefault(name, default)
        for name, value in flat.items():
            if kinds.get(name) == 'path':
                value = None if value in (None, '') else self.path(name, value)
            setattr(self, name, value)
        if self.work:
            self.source_tree = self.source_tree or self.work / 'source'
            self.game_tree = self.game_tree or self.source_tree
            self.objects = self.objects or self.work / 'objects'
            self.main_objects = self.main_objects or self.objects
            self.sharing = self.sharing or self.work / 'sharing'
            self.runtime = self.runtime or self.work / 'runtime'
        self.names = sorted(flat)

    def path(self, name, value):
        value = Path(os.path.expandvars(os.path.expanduser(str(value))))
        if name == 'git' and value.parent == Path('.'):       # a program found through PATH
            return value
        return value if value.is_absolute() else (self.file.parent / value).resolve()

    @property
    def external(self):
        return self.work / 'external'

    @property
    def library_folder(self):
        return self.work / 'libraries'

    @property
    def link_folder(self):
        return self.work / 'link'

    @property
    def app(self):
        return self.output / self.title_id

    def need(self, *names):
        missing = [n for n in names if not getattr(self, n, None)]
        if missing:
            raise Problem(f'{self.file.name} has no ' + ', '.join(missing))

    def problems(self):
        """What is wrong with the values themselves, before any stage looks at files."""
        found = []
        if not isinstance(self.jobs, int) or not 1 <= self.jobs <= 64:
            found.append('jobs must be a whole number from 1 to 64')
        for name in ('work', 'output'):
            if not getattr(self, name):
                found.append(f'{name} is not set')
        if not self.work or not self.output:
            return found
        if inside(self.work, self.output) or inside(self.output, self.work):
            found.append('work and output must be two folders, neither inside the other')
        for name in ('game_base', 'game_update', 'game_dlc', 'keys', 'firmware', 'port_source', 'deps', 'downloads', 'dxvk', 'fsr_sdk'):
            place = getattr(self, name)
            if not place:
                continue
            for own in ('work', 'output'):
                if inside(getattr(self, own), place):
                    found.append(f'{own} is inside {name}: this tool never writes there')
        return found


def inside(path, folder):
    path, folder = Path(os.path.abspath(path)), Path(os.path.abspath(folder))
    return path == folder or folder in path.parents


def own(cfg, path):
    """path, if this tool may write there."""
    if not (inside(path, cfg.work) or inside(path, cfg.output)):
        raise Problem(f'{path} is outside the work and output folders; nothing is written there')
    return Path(path)


# ---- files ------------------------------------------------------------------------------------------
def sha256(path):
    with open(path, 'rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def write_new(path, data):
    """Writes a file in one step, so that an interrupted run leaves the old one or none."""
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    new = path.with_name(path.name + '.new')
    new.write_bytes(data.encode('utf-8') if isinstance(data, str) else data)
    os.replace(new, path)


def write_json(path, value):
    write_new(path, json.dumps(value, indent=1, default=str) + '\n')


def read_json(path):
    try:
        return json.loads(Path(path).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None


def link_or_copy(source, dest):
    """A hard link, or a copy when dest is on another drive. The two are the same file then: never edit either."""
    source, dest = Path(source), Path(dest)
    dest.parent.mkdir(parents=True, exist_ok=True)
    if dest.exists() and dest.samefile(source):
        return
    new = dest.with_name(dest.name + '.new')
    new.unlink(missing_ok=True)
    try:
        os.link(source, new)
    except OSError:
        import shutil
        shutil.copyfile(source, new)
    os.replace(new, dest)


def put_aside(place, log, dry_run=False):
    """Nothing is deleted: a folder of another version, or a half-finished one, gets another name."""
    for number in range(1, 1000):
        aside = place.with_name(f'{place.name}-old-{number}')
        if not aside.exists():
            break
    log(f'{place.name} is of another version or not finished; it goes to {aside.name}, which can be deleted')
    if not dry_run:
        place.rename(aside)


# ---- is a stage up to date? -------------------------------------------------------------------------
def files_of(paths):
    for path in map(Path, paths):
        if path.is_dir():
            for base, folders, names in os.walk(path):
                folders[:] = [f for f in folders if f not in SKIP]
                for name in names:
                    yield Path(base) / name
        else:
            yield path


def time_of(path):
    try:
        return path.stat().st_mtime_ns
    except OSError:
        return None


def why_run(cfg, name, stage):
    """None when the stage's outputs are valid and newer than its inputs, else the reason to run it."""
    problems = [p for p in stage.check(cfg) if not p.startswith('warning: ')]
    if problems:
        return problems[0]
    state = read_json(state_file(cfg, name)) or {}
    if state.get('started') and not state.get('finished'):
        return 'it did not finish the last time'
    values = options_of(cfg, stage)
    if state.get('finished') and state.get('options', values) != values:
        return 'an option changed'
    made = [(time_of(p), p) for p in files_of(stage.outputs(cfg))]
    if not made:
        return None                 # nothing to make with these options, and check() is content
    if missing := [p for t, p in made if t is None]:
        return f'{missing[0].name} is missing'
    oldest = min(made)[0]
    for path in files_of(stage.inputs(cfg)):
        when = time_of(path)
        if when is not None and when > oldest:
            return f'{path.name} is newer than the result'
    return None


def options_of(cfg, stage):
    return {name: str(getattr(cfg, name, None)) for name in getattr(stage, 'OPTIONS', ())}


def state_file(cfg, name):
    return cfg.work / 'state' / f'{name}.json'


# ---- running a program ------------------------------------------------------------------------------
def shown(argv):
    return subprocess.list2cmdline([str(a) for a in argv])


def run(cfg, log, argv, cwd=None, env=None, name=None, good=(0,), quiet=False):
    """Runs one program with a literal argument list, never through a shell. Its output goes to work/logs/<name>.log.

    With cfg.dry_run only the command is shown. Returns the exit code; one that is not in good raises Problem with the last lines."""
    argv = [str(a) for a in argv]
    if cfg.dry_run:
        log('would run: ' + shown(argv) + (f'   (in {cwd})' if cwd else ''))
        return 0
    file = cfg.work / 'logs' / f'{name or Path(argv[0]).stem}.log'
    file.parent.mkdir(parents=True, exist_ok=True)
    values = {**os.environ, 'PYTHONDONTWRITEBYTECODE': '1', 'PYTHONIOENCODING': 'utf-8', 'PYTHONUNBUFFERED': '1', **{k: str(v) for k, v in (env or {}).items()}}
    temp = cfg.work / 'tmp'
    temp.mkdir(parents=True, exist_ok=True)
    values |= {'TEMP': str(temp), 'TMP': str(temp)}
    flags = subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS if os.name == 'nt' else 0
    start = time.time()
    with open(file, 'ab') as out:
        out.write(f'\n--- {time.strftime("%Y-%m-%d %H:%M:%S")} {shown(argv)}\n'.encode())
        out.flush()
        begin = out.tell()
        try:
            code = subprocess.run(argv, cwd=cwd, env=values, stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT, creationflags=flags).returncode
        except OSError as error:
            raise Problem(f'{argv[0]} cannot be started: {error}') from None
    if code not in good:
        with open(file, 'rb') as stream:
            stream.seek(begin)
            lines = [l for l in stream.read()[-20000:].decode('utf-8', 'replace').splitlines() if l.strip()]
        for line in lines[-15:]:
            log('  ' + line)
        raise Problem(f'{Path(argv[0]).name} ended with code {code}, see {file}')
    if not quiet:
        log(f'{name or Path(argv[0]).stem}: {time.time() - start:.0f} s')
    return code


def output_of(argv, cwd=None):
    """What a short program prints. Only for looking: used in dry runs and checks as well."""
    flags = subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0
    try:
        done = subprocess.run([str(a) for a in argv], cwd=cwd, stdin=subprocess.DEVNULL, capture_output=True, creationflags=flags)
    except OSError as error:
        raise Problem(f'{argv[0]} cannot be started: {error}') from None
    if done.returncode:
        raise Problem(f'{shown(argv)}: ' + (done.stderr.decode('utf-8', 'replace').strip().splitlines() or ['no message'])[-1])
    return done.stdout.decode('utf-8', 'replace')


# ---- the size limit ---------------------------------------------------------------------------------
def segments(elf):
    """The loadable segments of a 64-bit ELF file."""
    with open(elf, 'rb') as stream:
        head = stream.read(64)
        if len(head) < 64 or head[:5] != b'\x7fELF\x02':
            raise Problem(f'{elf} is not a 64-bit ELF file')
        width, count = struct.unpack_from('<HH', head, 54)
        stream.seek(struct.unpack_from('<Q', head, 32)[0])
        table = [struct.unpack_from('<IIQQQQQQ', stream.read(width)) for _ in range(count)]
    return [dict(flags=s[1], file=s[5], memory=s[6]) for s in table if s[0] == 1]


def load_size(elf):
    return sum(s['memory'] for s in segments(elf))


def too_large(size):
    """None, or why a program of this size to load must not be used."""
    if size < LOAD_LIMIT:
        return None
    return (f'the program needs {size:,} bytes to load. The limit is {LOAD_LIMIT:,}, the largest that is known to start on the console: '
            f'{size - LOAD_LIMIT + 1:,} bytes too many. It is not used. The usual causes: main compiled with the exact NaN checks, or the shared fighter code left out')


# ---- the driver's stages ----------------------------------------------------------------------------
def stage_number(text):
    match = re.fullmatch(r's?(\d\d)(_\w+)?', str(text).lower())
    if not match:
        raise Problem(f'"{text}" is not a stage; it looks like s50')
    return int(match[1])
