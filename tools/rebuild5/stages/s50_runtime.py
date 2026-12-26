# SPDX-License-Identifier: GPL-3.0-or-later
"""The port's own C to PS5 objects: tools/ps5/build_runtime.py of the port's source, into work/runtime.

That script reads the names of the fighter modules from dump/nro of its own tree, so the game has to be unpacked first.
All 122 files are compiled each time; it takes about a minute.
"""
import re

import common
import parts
from common import Problem

NAME = 'Compile the runtime'
OPTIONS = ('deps', 'dxvk', 'vkd3d')
MODULES = 98                        # fighter modules of the game


def inputs(cfg):
    tree = cfg.source_tree
    return [*(tree / n for n in ('runtime', 'ssbu-recomp/runtime', 'third_party/libvpx', 'tools/ps4', 'tools/ps5', 'tools/linux/make_overlay_font.py')),
            parts.dxvk(cfg) / 'include', parts.vkd3d(cfg) / 'include']


def outputs(cfg):
    return [cfg.runtime / 'runtime.rsp']


def objects(cfg):
    """The runtime's objects, as the list of the last build names them."""
    file = cfg.runtime / 'runtime.rsp'
    return [common.Path(l.strip().strip('"')) for l in file.read_text(encoding='utf-8').splitlines() if l.strip()] if file.is_file() else []


def module_names(cfg):
    text = (cfg.runtime / 'gen/nro_table.c').read_text(encoding='utf-8')
    return re.findall(r'^extern const RtModule rt_module_(\w+);$', text, re.M)


def modules_in_place(cfg, log):
    """dump/nro of the source tree. When the game was unpacked elsewhere (game_tree in the toml), links to those files are made."""
    here, there = cfg.source_tree / 'dump/nro', cfg.game_tree / 'dump/nro'
    found = sorted(there.glob('*.nro'))
    if len(found) != MODULES:
        if not (cfg.dry_run and not found):
            raise Problem(f'{there} has {len(found)} fighter modules, not {MODULES}: unpack the game first')
        log(f'{there} has no modules yet; an earlier stage makes them')
    if here.is_dir() and there.is_dir() and here.samefile(there):
        return
    if cfg.dry_run:
        log(f'would link {len(found)} modules into {here}')
        return
    for file in found:
        common.link_or_copy(file, common.own(cfg, here / file.name))


def run(cfg, log):
    cfg.need('deps')
    modules_in_place(cfg, log)
    list_file = common.own(cfg, cfg.runtime) / 'runtime.rsp'
    if not cfg.dry_run:
        list_file.unlink(missing_ok=True)       # an interrupted build must not look finished
    common.run(cfg, log, [cfg.python, '-u', cfg.source_tree / 'tools/ps5/build_runtime.py', '--deps', cfg.deps, '--dxvk', parts.dxvk(cfg),
                          '--vkd3d', parts.vkd3d(cfg), '--out', cfg.runtime, '--jobs', cfg.jobs], cwd=cfg.source_tree, name='runtime')
    if not cfg.dry_run:
        log(f'{len(objects(cfg))} objects')


def check(cfg):
    found = objects(cfg)
    if not found:
        return ['the runtime has not been compiled']
    missing = [o for o in found if not o.is_file()]
    if missing:
        return [f'{len(missing)} runtime objects are missing, the first is {missing[0].name}']
    if len({o.name for o in found}) != len(found):
        return ['two runtime objects have the same name']
    names = module_names(cfg)
    if len(names) != MODULES or len(set(names)) != MODULES:
        return [f'the runtime was compiled for {len(names)} fighter modules, not {MODULES}']
    return []
