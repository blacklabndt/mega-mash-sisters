# SPDX-License-Identifier: GPL-3.0-or-later
"""The code that the fighters have in common, once instead of up to 98 times: <sharing>/batch01 to batch19.

The fighter modules are divided into 19 batches: the first and the last by name, the others in the order of their names, up to 290 MB of C
each. For every batch sharing/share.py writes changed C (functions that differ only in constants and in what they call become one function
with parameters), and sharing/compile_shared.py compiles it and compares its functions with those of the objects it replaces. The link takes
the batches in place of the fighters' own objects; without them the program is far too large.

Two batches are written at a time and one is compiled at a time, as in the recorded run: 94 minutes, 4.9 GB. A finished batch is kept.
"""
import shutil
import threading
from concurrent.futures import ThreadPoolExecutor

import common
import inputs_common as ic
from common import Problem

NAME = 'Share the fighters\' common code'
OPTIONS = ('game_tree', 'objects', 'sharing', 'deps')
FIRST = ['lua2cpp_mario', 'lua2cpp_luigi', 'lua2cpp_donkey', 'lua2cpp_link', 'lua2cpp_pikachu', 'lua2cpp_kirby']
LAST = ['lua2cpp_common', 'lua2cpp_item']
BATCHES, CAP = 19, 290_000_000
WORKERS = 4                         # compilers at a time at most; each can need several GB


def divide(sizes):
    """[[modules of batch 1], ...] from {module: bytes of its C}."""
    found, size = [list(FIRST)], 0
    for name in sorted(set(sizes) - set(FIRST) - set(LAST)):
        if not size or size + sizes[name] > CAP:
            found.append([])
            size = 0
        found[-1].append(name)
        size += sizes[name]
    return [*found, list(LAST)]


def batches(cfg):
    names = ic.fighter_names(cfg)
    if len(names) != ic.FIGHTERS or set(FIRST + LAST) - set(names):
        raise Problem('the game is not unpacked yet')
    sizes = {n: sum(p.stat().st_size for p in ic.c_folder(cfg, n).glob('g*.c')) for n in names}
    if not all(sizes.values()):
        raise Problem('the game\'s C is not written yet: run s30 first')
    found = divide(sizes)
    if len(found) != BATCHES:
        raise Problem(f'the fighters make {len(found)} batches; the link expects {BATCHES}')
    return found


def folder(cfg, number):
    return cfg.sharing / f'batch{number:02}'


def sources(cfg, modules):
    for name in modules:
        for unit in ic.manifest(ic.c_folder(cfg, name)):
            yield ic.c_folder(cfg, name) / unit
            yield ic.object_folder(cfg, name) / (unit.removesuffix('.c') + '.o')


def newest(cfg, modules):
    files = [cfg.game_tree / 'runtime/recomp.h', *sources(cfg, modules)]
    lost = [p for p in files if not p.is_file()]
    if lost:
        raise Problem(f'{lost[0]} is missing: compile the game\'s code first')
    return max(p.stat().st_mtime_ns for p in files)


def written(cfg, number, modules, after):
    """Whether share.py finished this batch for the present C and objects. It writes summary.json last."""
    top = folder(cfg, number)
    mark = top / 'summary.json'
    if not mark.is_file() or mark.stat().st_mtime_ns < after:
        return False
    return (common.read_json(top / 'sharing.json') or {}).get('modules') == modules


def problem(cfg, number, modules, after):
    top = folder(cfg, number)
    if not written(cfg, number, modules, after):
        return f'{top.name} is not written yet, or is older than the code it shares'
    mark = top / 'checked.json'
    if not mark.is_file() or mark.stat().st_mtime_ns < (top / 'summary.json').stat().st_mtime_ns:
        return f'{top.name} is not compiled yet'
    plan = common.read_json(top / 'sharing.json')
    lost = [f for f in [*plan['unit_opt'], *('shared/' + s['unit'] for s in plan['shared_units'])] if not ic.is_object((top / f).with_suffix('.o'))]
    return f'{top.name}: the object of {lost[0]} is missing' if lost else None


def inputs(cfg):
    try:
        return [cfg.game_tree / 'runtime/recomp.h', ic.HERE / 'sharing', *(p for m in batches(cfg) for p in sources(cfg, m))]
    except Problem:
        return []


def outputs(cfg):
    return [ic.sharing_record(cfg)] if ic.ours(cfg, cfg.sharing) else []


def check(cfg):
    try:
        found = [text for number, modules in enumerate(batches(cfg), 1) if (text := problem(cfg, number, modules, newest(cfg, modules)))]
    except Problem as error:
        return [str(error)]
    return [f'{len(found)} of {BATCHES} batches are not ready, the first: {found[0]}'] if found else []


def run(cfg, log):
    cfg.need('deps')
    if cfg.dry_run and not (ic.build(cfg) / 'nro').is_dir():
        return log(f'would write and compile {BATCHES} batches of shared code in {cfg.sharing}')
    ic.must_be_ours(cfg, cfg.sharing, 'sharing')
    plan = batches(cfg)
    if cfg.dry_run:
        for number, modules in enumerate(plan, 1):
            log(f'batch {number}: ' + ', '.join(m.removeprefix('lua2cpp_') for m in modules))
    tools, stop, compiling = ic.HERE / 'sharing', threading.Event(), threading.Lock()
    after = {} if cfg.dry_run else {n: newest(cfg, m) for n, m in enumerate(plan, 1)}
    waiting = [n for n in after if problem(cfg, n, plan[n - 1], after[n])] if after else list(range(1, BATCHES + 1))
    log(f'{len(waiting)} of {BATCHES} batches to make')
    if waiting and not cfg.dry_run:
        ic.room(cfg, 's38', sum(p.stat().st_size for p in cfg.sharing.rglob('*') if p.is_file()) if cfg.sharing.is_dir() else 0)
        common.own(cfg, cfg.sharing).mkdir(parents=True, exist_ok=True)
        common.write_json(cfg.sharing / 'batches.json', plan)

    def one(number):
        if stop.is_set():
            return
        top, modules = folder(cfg, number), plan[number - 1]
        try:
            if cfg.dry_run or not written(cfg, number, modules, after[number]):
                if not cfg.dry_run and top.is_dir():
                    shutil.rmtree(common.own(cfg, top))         # of an older plan or an interrupted run; this stage made it
                common.run(cfg, log, [cfg.python, '-u', tools / 'share.py', *modules, '--batch', number, '--source', ic.build(cfg) / 'nro',
                                      '--objects', cfg.objects / 'nro-pic', '--out', top], name=f'share{number:02}')
            with compiling:
                if stop.is_set():
                    return
                common.run(cfg, log, [cfg.python, '-u', tools / 'compile_shared.py', top, '--clang', cfg.deps / 'windows/llvm/bin/clang.exe',
                                      '--sdk', cfg.deps / 'ps5-payload-sdk/target/include', '--runtime', cfg.game_tree / 'runtime',
                                      '--objects', cfg.objects / 'nro-pic', '--workers', min(WORKERS, cfg.jobs)], name=f'compile{number:02}')
            if not cfg.dry_run:
                said = common.read_json(top / 'checked.json')
                log(f'{top.name}: {said["original"] / 1e6:.0f} MB became {said["shared"] / 1e6:.0f} MB')
        except BaseException:
            stop.set()                  # the batches that run go on to their end, no other starts
            raise
    if cfg.dry_run:
        return one(1)
    with ThreadPoolExecutor(2) as pool:
        list(pool.map(one, waiting))
    said = [common.read_json(folder(cfg, n) / 'checked.json') for n in after]
    common.write_json(ic.sharing_record(cfg), dict(batches=plan, original=sum(s['original'] for s in said), shared=sum(s['shared'] for s in said)))
