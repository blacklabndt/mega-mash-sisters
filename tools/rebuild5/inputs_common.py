# SPDX-License-Identifier: GPL-3.0-or-later
"""What the stages from the game files to the game's objects share (s10 to s39).

Keys of the toml they use, besides those that common.py lists; each may be left out:
    game_python     a Python with the module pycryptodomex, for unpacking and translating; otherwise python has to have it
    vcvars          vcvars64.bat of Microsoft's Build Tools, and
    clang_cl        a clang-cl.exe. With both, the unpacking step also tests that compiler, as in the recorded run. Without them that
                    test is skipped: nothing in these stages needs a compiler for Windows
    verify_inputs   true (the default): every part of the base and of the update is read once and compared with its own checksum

The key files are only ever named by their path. Nothing here opens them; the port's own tools read them in place.
"""
import os
import struct
import subprocess
from pathlib import Path

import common
from common import Problem

HERE = Path(__file__).resolve().parent
REQUIRED = '13.0.5'
MAIN_BUILD_ID = '21450C647B8C5940ED5B68218EA128FD3C5D597D'      # of the program of 13.0.5; tools/game_version.py has the same
UPDATE_VERSION = 0x1F0000                                       # the title version of the update 13.0.5 (v31)
APP = '01006A800016E000'
BOOT = ('main', 'subsdk0', 'sdk')                               # the modules besides the fighters'
FIGHTERS, FONTS, DLC = 98, 11, 99
SPACE = {'s20': 18_800_000_000, 's30': 6_300_000_000, 's35': 2_600_000_000, 's38': 5_300_000_000}     # new bytes, as measured
RESERVE = 5_000_000_000


# ---- places -----------------------------------------------------------------------------------------
def game_files(cfg):
    return cfg.work / 'game-files'


def dump(cfg):
    return cfg.game_tree / 'dump'


def build(cfg):
    return cfg.game_tree / 'build'


def inputs_record(cfg):
    return cfg.work / 'inputs.json'


def unpacked_record(cfg):
    return cfg.work / 'unpacked.json'


def generated_record(cfg):
    return cfg.work / 'generated.json'


def objects_record(cfg):
    return cfg.work / 'objects.json'


def sharing_record(cfg):
    return cfg.work / 'sharing.json'


def ours(cfg, folder):
    """Whether this tool made the folder. The toml may name a finished one elsewhere: that is checked, never written."""
    return common.inside(folder, cfg.work)


def must_be_ours(cfg, folder, name):
    if not ours(cfg, folder):
        raise Problem(f'{name} in the toml names {folder}, outside the work folder. That folder is only used as it is, and it is not complete')


def expected():
    """Sizes and checksums of what the recorded run made of 13.0.5 (compare_inputs.py --record writes the file)."""
    return common.read_json(HERE / 'expected-inputs.json') or {}


def game_python(cfg):
    other = getattr(cfg, 'game_python', None)
    return cfg.path('game_python', other) if other else cfg.python


# ---- the PC -----------------------------------------------------------------------------------------
def keys_folder(cfg):
    """The folder with prod.keys, whether the toml names the folder or the file. Says what is wrong without looking into the file."""
    cfg.need('keys')
    folder = cfg.keys if cfg.keys.is_dir() else cfg.keys.parent
    if not cfg.keys.exists():
        raise Problem(f'keys: {cfg.keys} does not exist. Name the folder that has your console\'s prod.keys')
    if cfg.keys.is_file() and cfg.keys.name.lower() not in ('prod.keys', 'title.keys'):
        raise Problem(f'keys: the file has to be called prod.keys; {cfg.keys.name} is not read')
    file = folder / 'prod.keys'
    if not file.is_file():
        raise Problem(f'keys: there is no prod.keys in {folder}')
    if not file.stat().st_size:
        raise Problem(f'keys: {file} is empty')
    return folder


def no_strays(allowed=()):
    """The port's tools take many switches from SSBU_* variables. One that is left over would silently change the result."""
    found = sorted(n for n in os.environ if n.upper().startswith('SSBU_') and n not in allowed)
    if found:
        raise Problem('these environment variables change what the tools make; remove them first: ' + ', '.join(found))


def room(cfg, stage, have=0):
    """Stops when the drive of the work folder cannot take what the stage will write."""
    place = cfg.work
    while not place.exists() and place != place.parent:
        place = place.parent
    import shutil
    free, wanted = shutil.disk_usage(place).free, max(0, SPACE[stage] - have) + RESERVE
    if free < wanted:
        raise Problem(f'the drive of the work folder has {free / 1e9:.0f} GB free; this step needs {wanted / 1e9:.0f} GB')


def vc_environment(cfg, log):
    """The recorded run's environment for the unpacking step, or the one that skips the compiler's test."""
    vcvars, clang_cl = getattr(cfg, 'vcvars', None), getattr(cfg, 'clang_cl', None)
    if not vcvars or not clang_cl:
        return {'SSBU_COMPILER_CHECK_SOFT': '1', 'SSBU_DISCORD': '0'}
    vcvars, clang_cl = Path(vcvars), Path(clang_cl)
    for name, file in (('vcvars', vcvars), ('clang_cl', clang_cl)):
        if not file.is_file():
            raise Problem(f'{name}: {file} does not exist. Correct it, or remove both vcvars and clang_cl from the toml')
    env = {'SSBU_CLANG': clang_cl, 'SSBU_DISCORD': '0'}
    if cfg.deps:
        env['CL'] = '/clang:-resource-dir=' + (cfg.deps / 'windows/llvm/lib/clang/18').as_posix()
    if cfg.dry_run:
        log(f'would take the compiler\'s environment from {vcvars}')
        return env
    # cmd's own quoting: the one place where a command line is not a list
    text = subprocess.run(f'cmd /d /s /c ""{vcvars}" >nul && set"', capture_output=True, text=True).stdout
    found = dict(l.split('=', 1) for l in text.splitlines() if '=' in l[1:])
    if 'INCLUDE' not in found:
        raise Problem(f'{vcvars} did not set up the compiler')
    return {**found, **env}


# ---- packages: only their tables, which are not encrypted -----------------------------------------------
def _table(stream, at, card):
    """[(name, place, size)] of a PFS0 or, on a game card, an HFS0 table."""
    magic, width = (b'HFS0', 0x40) if card else (b'PFS0', 0x18)
    stream.seek(at)
    head = stream.read(16)
    if head[:4] != magic:
        raise Problem(f'{Path(stream.name).name}: its table is damaged')
    count, length = struct.unpack_from('<II', head, 4)
    if count > 4096 or length > 1 << 20:
        raise Problem(f'{Path(stream.name).name}: its table is damaged')
    table = stream.read(count * width + length)
    if len(table) < count * width + length:
        raise Problem(f'{Path(stream.name).name}: the file ends inside its table; it is not complete')
    names, start = table[count * width:], at + 16 + count * width + length
    found = []
    for i in range(count):
        place, size, name = struct.unpack_from('<QQI', table, i * width)
        found.append((names[name:names.index(b'\0', name)].decode('utf-8', 'replace'), start + place, size))
    return found


def package(path):
    """(kind, [(name, place, size)]) of a file: nsp, nsz, xci or nca."""
    path = Path(path)
    if not path.is_file():
        raise Problem(f'{path} does not exist')
    size = path.stat().st_size
    with open(path, 'rb') as stream:
        head = stream.read(0x200)
        if head[:4] == b'PFS0':
            kind, parts = 'nsz' if path.suffix.lower() == '.nsz' else 'nsp', _table(stream, 0, False)
        elif head[0x100:0x104] == b'HEAD':
            secure = [p for n, p, _ in _table(stream, struct.unpack_from('<Q', head, 0x130)[0], True) if n == 'secure']
            if not secure:
                raise Problem(f'{path.name} is a game card image without the game\'s partition')
            kind, parts = 'xci', _table(stream, secure[0], True)
        elif path.suffix.lower() == '.nca':
            return 'nca', [(path.name, 0, size)]
        else:
            raise Problem(f'{path.name} is not a game package (.nsp, .nsz, .xci or .nca)')
    for name, place, length in parts:
        if place + length > size:
            raise Problem(f'{path.name} is not complete: it should have {place + length - size:,} bytes more')
    return kind, parts


def damaged(path, log=None):
    """[names] of the parts whose content is not what their name says: an .nca is named after the first half of its SHA-256."""
    import hashlib
    kind, parts = package(path)
    if kind == 'nsz':
        return []                       # compressed: the names belong to the unpacked parts
    bad = []
    with open(path, 'rb') as stream:
        for name, place, size in parts:
            wanted = name.split('.')[0].lower()
            if not name.lower().endswith('.nca') or len(wanted) != 32 or set(wanted) - set('0123456789abcdef'):
                continue
            stream.seek(place)
            total, left = hashlib.sha256(), size
            while left:
                piece = stream.read(min(left, 1 << 24))
                if not piece:
                    break
                total.update(piece)
                left -= len(piece)
            if left or total.hexdigest()[:32] != wanted:
                bad.append(name)
            if log and size > 1 << 30:
                log(f'read {name}, {size:,} bytes')
    return bad


# ---- the game's modules -------------------------------------------------------------------------------
def build_id(path):
    """The build id in the head of a module (NSO), as tools/game_version.py writes it, or None."""
    try:
        with open(path, 'rb') as stream:
            head = stream.read(0x60)
    except OSError:
        return None
    return head[0x40:0x60].hex().rstrip('0').upper() if len(head) == 0x60 and head[:4] == b'NSO0' else None


def fighter_names(cfg):
    return sorted(p.stem for p in (dump(cfg) / 'nro').glob('*.nro'))


def c_folder(cfg, name):
    return build(cfg) / name if name in BOOT else build(cfg) / 'nro' / name


def object_folder(cfg, name):
    return cfg.main_objects / name if name == 'main' else cfg.objects / name if name in BOOT else cfg.objects / 'nro-pic' / name


def manifest(folder):
    """{C file: instructions of its biggest function}, with g_module.c, which the list leaves out."""
    try:
        rows = [l.split('\t') for l in (folder / 'manifest.tsv').read_text(encoding='utf-8').splitlines() if l]
        return {**{r[0]: int(r[2]) for r in rows}, 'g_module.c': 0}
    except (OSError, ValueError, IndexError):
        raise Problem(f'{folder / "manifest.tsv"} is missing or damaged: write the C again') from None


def is_object(path):
    """A 64-bit x86 object file, by its head."""
    try:
        with open(path, 'rb') as stream:
            head = stream.read(20)
    except OSError:
        return False
    return len(head) == 20 and head[:5] == b'\x7fELF\x02' and struct.unpack_from('<HH', head, 16) == (1, 62)
