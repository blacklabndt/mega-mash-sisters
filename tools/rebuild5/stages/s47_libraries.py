# SPDX-License-Identifier: GPL-3.0-or-later
"""DXVK, vkd3d, Opus, libvpx and FSR for the PS5, compiled from their sources.

libraries = "ready"  nothing is made; the finished ones in base_tree are linked
libraries = "build"  base_tree/rebuild/libraries.py copies the sources into work/libraries and compiles them there

That script made libraries that are the same to the byte as the ready ones, except FSR's: AMD's shader compiler numbers the shaders in
another order each time. The script puts them in a fixed order, but a program with that FSR object has never been started on a console.
"""
import common
import parts
from common import Problem

NAME = 'DXVK, the shader compiler, the codecs and FSR'
OPTIONS = ('libraries',)


def made(cfg):
    return [parts.built_tree(cfg) / n for n in [*parts.ARCHIVES, *parts.OTHER_ARCHIVES, parts.FSR_OBJECT, 'dxvk-build/compile_commands.json']]


def inputs(cfg):
    if cfg.libraries != 'build':
        return []
    base = cfg.base_tree
    return [base / n for n in ('dxvk', 'shader-compiler/vkd3d-2.1', 'shader-compiler/build.py', 'configure.ps1', 'build-libs.ps1', 'build-media.py', 'ps5-cross.ini',
                               'rebuild/libraries.py', 'rebuild/worktree.py')]


def outputs(cfg):
    return [cfg.work / 'libraries/libraries.json'] if cfg.libraries == 'build' else []


def run(cfg, log):
    cfg.need('deps', 'base_tree')
    if cfg.libraries != 'build':
        if problems := check(cfg):
            raise Problem(problems[0])
        log('libraries = "ready": the finished ones in base_tree are linked')
        return
    # The scripts find the toolchain and AMD's SDK by their places beside base_tree, so the toml has to name those. Of the toolchain's
    # place only the depth is tested here, not the folder names, which are fixed in those scripts.
    beside = cfg.base_tree.parent
    for name, pattern in (('deps', '*/*/deps'), ('fsr_sdk', 'amd-fsr31-sdk')):
        given = getattr(cfg, name)
        if not given or not given.exists() or not any(given.samefile(place) for place in beside.glob(pattern)):
            raise Problem(f'with libraries = "build", {name} has to be at {beside / pattern}: the build scripts have that place fixed')
    work = cfg.work / 'libraries'
    if work.exists() and any(work.iterdir()):
        for number in range(1, 1000):               # nothing is deleted: the half-finished folder is put aside
            aside = cfg.work / f'libraries-old-{number}'
            if not aside.exists():
                break
        log(f'an earlier folder is there; it goes to {aside.name}. Remove it with rebuild/worktree.py --remove, not by hand: it has links to the toolchain')
        if not cfg.dry_run:
            work.rename(aside)
    common.run(cfg, log, [cfg.python, '-u', cfg.base_tree / 'rebuild/libraries.py', '--root', cfg.base_tree, '--work', work, '--python', cfg.python,
                          '--pwsh', cfg.pwsh, '--deps', cfg.deps], name='libraries', good=(0, 3))
    if cfg.dry_run:
        return
    result = common.read_json(work / 'libraries.json') or {}
    broken = [n for n, step in result.get('steps', {}).items() if step['exit code']]
    if broken or not result:
        raise Problem('these parts could not be compiled: ' + ', '.join(broken or ['all']) + f'; the logs are in {work}')
    for name, kind in result.get('results', {}).items():
        if kind != 'identical':
            log(f'{name}: {kind}')


def check(cfg):
    if not cfg.base_tree:
        return [f'{cfg.file.name} has no base_tree']
    files = made(cfg) if cfg.libraries == 'build' else [cfg.base_tree / n for n in [*parts.ARCHIVES, *parts.OTHER_ARCHIVES]]
    missing = [f for f in files if not f.is_file()]
    return [f'{len(missing)} library files are missing, the first is {missing[0]}'] if missing else []
