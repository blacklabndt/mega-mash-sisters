# SPDX-License-Identifier: GPL-3.0-or-later
"""The generated C to PS5 objects: 1,578 of them, with the commands and the optimisation levels of the recorded run.

    main                  <main_objects>/main, compiled with RT_EXACT_NAN=0
    sdk, subsdk0          <objects>/sdk, <objects>/subsdk0
    the 98 fighters       <objects>/nro-pic/<module>, position independent

RT_EXACT_NAN=0 leaves out the checks that give a NaN the exact bits it has on the original processor. With them main is 24 MB larger, and the
linked program (1,122 MB) is over the size that is known to start on the console. Nothing else is compiled without them.

The level of an object follows from the size of its biggest function; objects-levels.json has the three that need another one. No other level
is tried: an object that fails, or takes longer than LIMIT seconds, is named, and the stage fails after the others are done.
work/objects.jsonl has one line per finished object, with everything its content depends on; only objects without a matching line are
compiled. Recorded run: 23 minutes for main with 6 jobs (13 with 10), 90 for the rest with 6 jobs; 2.4 GB.
"""
import ctypes
import hashlib
import json
import os
import re
import subprocess
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import common
import inputs_common as ic
from common import Problem

NAME = 'Compile the game\'s code'
OPTIONS = ('deps', 'game_tree', 'objects', 'main_objects')
LIMIT = 3600                    # seconds for one object, against a compiler that hangs
BIG = 50000                     # instructions of one function; such a file needs several GB, so they are compiled one at a time
HEADROOM = 2450                 # MB of memory that must be free before another compiler starts
FLAGS = ['-target', 'x86_64-sie-ps5', '-march=znver2', '-fPIE', '-fno-crash-diagnostics', '-femulated-tls', '-funwind-tables', '-fno-strict-aliasing',
         '-ffp-contract=off', '-Wno-parentheses-equality', '-Wno-unreachable-code-generic-assoc']
MAIN_FLAGS = ['-DRT_EXACT_NAN=0']


class Unit:
    """One C file. cxx is None until somebody looked whether it has guest exception handlers; those files are compiled as C++."""
    __slots__ = ('name', 'module', 'source', 'target', 'biggest', 'cxx')

    def __init__(self, name, module, source, target, biggest):
        self.name, self.module, self.source, self.target, self.biggest, self.cxx = name, module, source, target, biggest, None

    @property
    def wrapper(self):
        return self.target.with_name(self.target.stem + '_cxx.cpp')

    def level(self, levels):
        rule = '-O0' if self.biggest > BIG else '-O1' if self.biggest > 20000 or self.source.name == 'g_module.c' else '-O2'
        return levels.get(self.name, rule)

    def flags(self):
        if self.module == 'main':
            return MAIN_FLAGS
        if self.module in ic.BOOT:
            return []
        # A fighter's functions are hidden, so that calls between them are direct; its table is not, the runtime looks it up. The C++ files
        # are not either: their exception types must be the ones of the program.
        return ['-fPIC', *([] if self.cxx or self.source.name == 'g_module.c' else ['-fvisibility=hidden'])]


def units(cfg):
    found = []
    for module in [*ic.BOOT, *ic.fighter_names(cfg)]:
        folder, home = ic.c_folder(cfg, module), ic.object_folder(cfg, module)
        prefix = module if module in ic.BOOT else 'nro-pic/' + module
        for file, biggest in ic.manifest(folder).items():
            stem = file.removesuffix('.c')
            found.append(Unit(f'{prefix}/{stem}.o', module, folder / file, home / (stem + '.o'), biggest))
    return found


def levels():
    said = common.read_json(ic.HERE / 'objects-levels.json')
    if not said or 'levels' not in said:
        raise Problem('objects-levels.json of this tool is missing')
    return said['levels']


def headers(cfg):
    """recomp.h, module.h and what they include from runtime/."""
    top, found, waiting = cfg.game_tree / 'runtime', [], ['recomp.h', 'module.h']
    while waiting:
        file = top / waiting.pop()
        if file in found or not file.is_file():
            continue
        found.append(file)
        waiting += re.findall(r'^\s*#\s*include\s+"([^"]+)"', file.read_text(encoding='utf-8', errors='replace'), re.M)
    if top / 'recomp.h' not in found:
        raise Problem(f'{top / "recomp.h"} is missing')
    return sorted(found)


def clang(cfg):
    cfg.need('deps')
    return cfg.deps / 'windows/llvm/bin/clang.exe'


def sdk(cfg):
    return cfg.deps / 'ps5-payload-sdk/target/include'


def command(cfg, unit, level, target):
    found = [clang(cfg), *FLAGS, '-I', cfg.game_tree / 'runtime', '-isystem', sdk(cfg)]
    if unit.cxx:
        found += ['-std=gnu++20', '-fexceptions', '-fcxx-exceptions', '-isystem', sdk(cfg) / 'c++/v1']
    # no path of this PC may get into an object; none did when this was written
    found += [f'-ffile-prefix-map={cfg.game_tree}=game', f'-ffile-prefix-map={unit.target.parent}=objects']
    return [str(a) for a in [*found, level, *unit.flags(), '-c', unit.wrapper if unit.cxx else unit.source, '-o', target]]


def common_key(cfg):
    compiler = clang(cfg).stat()
    return hashlib.sha256(json.dumps([[common.sha256(h) for h in headers(cfg)], compiler.st_size, compiler.st_mtime_ns, FLAGS]).encode()).hexdigest()


def source_facts(unit):
    now = unit.source.stat()
    return [now.st_size, now.st_mtime_ns]


def key(unit, level, shared):
    return hashlib.sha256(json.dumps([shared, unit.name, level, bool(unit.cxx), unit.flags()]).encode()).hexdigest()[:32]


# ---- what is done -----------------------------------------------------------------------------------
def journal(cfg):
    return cfg.work / 'objects.jsonl'


def finished(cfg):
    """{object: its last line}. A line cut off by a crash is skipped."""
    found = {}
    if journal(cfg).is_file():
        for line in journal(cfg).read_text(encoding='utf-8').splitlines():
            try:
                row = json.loads(line)
                found[row['name']] = row
            except (ValueError, KeyError, TypeError):
                pass
    return found


def why_not(unit, done, level, shared, newest, mine):
    """None when the object is valid, else the reason."""
    if not unit.target.is_file():
        return 'missing'
    try:
        facts = source_facts(unit)
    except OSError:
        return 'its C is missing'
    if unit.target.stat().st_mtime_ns < max(newest, facts[1]):
        return 'older than its C'
    if not ic.is_object(unit.target):
        return 'damaged'
    if not mine:
        return None
    row = done.get(unit.name)
    if not row or row['source'] != facts or row['bytes'] != unit.target.stat().st_size:
        return 'not recorded as finished'
    unit.cxx = row['cxx']
    return None if row['key'] == key(unit, level, shared) else 'made with other options or headers'


def todo(cfg):
    """(all units, [(unit, reason)] of those that have to be compiled)."""
    every, done, table, shared = units(cfg), finished(cfg), levels(), common_key(cfg)
    newest = max(h.stat().st_mtime_ns for h in headers(cfg))
    return every, [(u, why) for u in every
                   if (why := why_not(u, done, u.level(table), shared, newest, ic.ours(cfg, u.target)))]


def inputs(cfg):
    found = [clang(cfg), ic.HERE / 'objects-levels.json', *headers(cfg)]
    for module in [*ic.BOOT, *ic.fighter_names(cfg)]:
        folder = ic.c_folder(cfg, module)
        found += [folder / 'manifest.tsv', *(folder / u for u in ic.manifest(folder))]
    return found


def outputs(cfg):
    return [ic.objects_record(cfg)] if ic.ours(cfg, cfg.objects) or ic.ours(cfg, cfg.main_objects) else []


def check(cfg):
    if len(ic.fighter_names(cfg)) != ic.FIGHTERS:
        return ['the game is not unpacked yet']
    if not clang(cfg).is_file():
        return [f'deps: {clang(cfg)} does not exist']
    every, left = todo(cfg)
    if left:
        return [f'{len(left)} of {len(every)} objects are not ready, the first: {left[0][0].name}, {left[0][1]}']
    return []


# ---- compiling ----------------------------------------------------------------------------------------
class _Status(ctypes.Structure):
    _fields_ = [('length', ctypes.c_uint32), ('load', ctypes.c_uint32)] + [(n, ctypes.c_uint64) for n in ('tp', 'phys', 'tc', 'commit', 'tv', 'av', 'ev')]


def free_memory():
    """MB that a new program can get."""
    status = _Status()
    status.length = ctypes.sizeof(status)
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status))
    return min(status.phys, status.commit) >> 20


class Compiler:
    def __init__(self, cfg, log):
        self.cfg, self.log = cfg, log
        self.table, self.shared = levels(), common_key(cfg)
        self.lock, self.active, self.stop, self.failed = threading.Lock(), 0, False, []
        temp = common.own(cfg, cfg.work / 'tmp')
        temp.mkdir(parents=True, exist_ok=True)
        # the compiler takes options from this variable too
        self.env = {k: v for k, v in os.environ.items() if k.upper() not in ('CCC_OVERRIDE_OPTIONS', 'CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH')}
        self.env |= {'TEMP': str(temp), 'TMP': str(temp)}
        self.quiet = subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS if os.name == 'nt' else 0

    def wait(self):
        while not self.stop:
            with self.lock:
                if not self.active or free_memory() > HEADROOM:
                    self.active += 1
                    return True
            time.sleep(3)
        return False

    def one(self, unit):
        if not self.wait():
            return
        try:
            self.compile(unit)
        except Exception as error:
            self.failed.append(f'{unit.name}: {error}')
        finally:
            with self.lock:
                self.active -= 1

    def compile(self, unit):
        facts, level = source_facts(unit), unit.level(self.table)
        unit.cxx = b'__try' in unit.source.read_bytes() and unit.source.name != 'g_module.c'
        common.own(self.cfg, unit.target).parent.mkdir(parents=True, exist_ok=True)
        if unit.cxx:
            text = f'#include "recomp.h"\nextern "C" {{\n#include "{unit.source.as_posix()}"\n}}\n'
            if not unit.wrapper.is_file() or unit.wrapper.read_text(encoding='utf-8') != text:
                unit.wrapper.write_text(text, encoding='utf-8', newline='\n')
        else:
            unit.wrapper.unlink(missing_ok=True)            # the shared code's stage goes by whether this file is there
        partial = unit.target.with_name(unit.target.name + '.partial')
        began, start = time.time_ns(), time.time()
        try:
            done = subprocess.run(command(self.cfg, unit, level, partial), env=self.env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, timeout=LIMIT, creationflags=self.quiet)
        except subprocess.TimeoutExpired:
            raise Problem(f'not finished after {LIMIT} seconds at {level}') from None
        if done.returncode:
            text = done.stdout.decode('utf-8', 'replace')
            with self.lock, open(self.cfg.work / 'logs/objects-failed.log', 'a', encoding='utf-8') as out:
                out.write(f'--- {unit.name} at {level}, code {done.returncode}\n{text}\n')
            errors = [l for l in text.splitlines() if 'error:' in l]
            raise Problem(f'code {done.returncode} at {level}: {errors[0] if errors else "see logs/objects-failed.log; often too little memory"}')
        os.utime(partial, ns=(began, began))                # the time its C was read: a later change of the C shows
        os.replace(partial, unit.target)
        row = dict(name=unit.name, key=key(unit, level, self.shared), source=facts, cxx=unit.cxx, bytes=unit.target.stat().st_size, level=level,
                   seconds=round(time.time() - start, 1))
        with self.lock, open(journal(self.cfg), 'a', encoding='utf-8') as out:
            out.write(json.dumps(row) + '\n')

    def all(self, waiting):
        total, size, start = len(waiting), sum(u.source.stat().st_size for u in waiting), time.time()
        done = made = 0

        def step(unit):
            nonlocal done, made
            self.one(unit)
            with self.lock:
                done, made = done + 1, made + unit.source.stat().st_size
                if done % 25 == 0 or done == total:
                    spent = time.time() - start
                    self.log(f'{done} of {total} objects, {spent / 60:.0f} minutes, about {spent * (size - made) / made / 60:.0f} left')
        try:
            for part, workers in (([u for u in waiting if u.biggest <= BIG], self.cfg.jobs), ([u for u in waiting if u.biggest > BIG], 1)):
                with ThreadPoolExecutor(workers) as pool:
                    list(pool.map(step, part))
        except KeyboardInterrupt:
            self.stop = True
            raise


def run(cfg, log):
    if not (ic.build(cfg) / 'main/manifest.tsv').is_file():
        if cfg.dry_run:
            return log(f'would compile every C file of the game (1,578 in the recorded run) with {clang(cfg)}, {cfg.jobs} at a time')
        raise Problem('the game\'s C is not written yet: run s30 first')
    if not clang(cfg).is_file():
        raise Problem(f'deps: {clang(cfg)} does not exist')
    every, left = todo(cfg)
    waiting = [u for u, _ in left]
    table = levels()
    text = ', '.join(f'{sum(u.level(table) == n for u in waiting)} at {n}' for n in ('-O2', '-O1', '-O0'))
    log(f'{len(every)} objects, {len(waiting)} to compile' + (f': {text}' if waiting else ''))
    for unit in waiting:
        if not ic.ours(cfg, unit.target):
            ic.must_be_ours(cfg, unit.target, 'main_objects' if unit.module == 'main' else 'objects')
    if cfg.dry_run:
        if waiting:
            waiting[0].cxx = False
            log('the first: ' + common.shown(command(cfg, waiting[0], waiting[0].level(table), waiting[0].target)))
        return
    if waiting:
        ic.room(cfg, 's35', sum(u.target.stat().st_size for u in every if u.target.is_file()))
        (cfg.work / 'logs').mkdir(parents=True, exist_ok=True)
        compiler = Compiler(cfg, log)
        compiler.all(waiting)
        if compiler.failed:
            for text in compiler.failed[:10]:
                log('failed: ' + text)
            raise Problem(f'{len(compiler.failed)} objects could not be compiled, the first: {compiler.failed[0]}. The others are kept; run this again, '
                          'with fewer jobs if memory ran out')
    common.write_json(ic.objects_record(cfg), dict(objects=len(every), bytes=sum(u.target.stat().st_size for u in every), main_flags=MAIN_FLAGS))
