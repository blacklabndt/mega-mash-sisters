# SPDX-License-Identifier: GPL-3.0-or-later
"""The single objects beside the runtime and the libraries, compiled from source into work/parts.

The loader of the Vulkan driver, two base classes of DXVK's shader compiler (again, with type information), and the DXVK files that the port
changes: the frame generation, the second queue, the 120 Hz mode and the shader cache that is written off the frame threads.
"""
import json
import shlex
from pathlib import Path

import common
import parts
from common import Problem

NAME = 'Compile the loader and the changed DXVK files'
OPTIONS = ('deps',)


def folder(cfg):
    return cfg.work / 'parts'


def listing(cfg):
    return folder(cfg) / 'parts.json'


def plain_sources(cfg):
    spirv = parts.dxvk(cfg) / 'subprojects/dxbc-spirv'
    return {'radv_loader': cfg.source_tree / 'runtime/ps5/dxvk/radv_loader.cpp', 'spirv_mapping': spirv / 'spirv/spirv_mapping.cpp', 'util_log': spirv / 'util/util_log.cpp'}


def inputs(cfg):
    return [*plain_sources(cfg).values(), cfg.source_tree / 'runtime/ps5/fg/bridge', cfg.source_tree / 'runtime/ps5/dxvk', parts.dxvk_build(cfg) / 'compile_commands.json',
            parts.fsr_object(cfg)]


def outputs(cfg):
    return [listing(cfg)]


def objects(cfg):
    """[dict(group, name, file, sha256)] in link order; the groups are start, fg and cache"""
    return (common.read_json(listing(cfg)) or {}).get('objects', [])


def plain_commands(cfg):
    inc, dx = parts.sdk(cfg) / 'include', parts.dxvk(cfg)
    base = [parts.clang(cfg), '-target', 'x86_64-sie-ps5', '-isystem', inc / 'c++/v1', '-isystem', inc,
            f'-ffile-prefix-map={dx}=dxvk']                         # no place of this PC in the program
    spirv = dx / 'subprojects/dxbc-spirv'
    both = ['-fPIC', '-femulated-tls', '-O2', '-fno-stack-protector', '-fno-plt', '-fvisibility-nodllstorageclass=default', '-std=c++17', '-frtti',
            '-I', spirv, '-I', dx / 'include/spirv/include']        # with run-time type information, which DXVK's derived classes need
    source = plain_sources(cfg)
    return {'radv_loader': [*base, '-I', dx / 'include/vulkan/include', '-std=c++20', '-fvisibility=hidden', '-O2', '-fPIC', '-femulated-tls', '-c', source['radv_loader']],
            'spirv_mapping': [*base, *both, '-c', source['spirv_mapping']], 'util_log': [*base, *both, '-c', source['util_log']]}


def dxvk_command(cfg, original, source):
    """DXVK's own command for one of its files, for another source."""
    build = parts.dxvk_build(cfg)
    entries = [e for e in json.loads((build / 'compile_commands.json').read_text(encoding='utf-8')) if e['file'].replace('\\', '/').endswith('/' + original)]
    if len(entries) != 1:
        raise Problem(f'{build / "compile_commands.json"} has {len(entries)} entries for {original}')
    words = shlex.split(entries[0]['command'])
    words = words[1:words.index('-MD')]
    if '-DDXVK_PS4' not in words:
        raise Problem(f'{build} was not set up for the console')
    beside = (build / entries[0]['file']).resolve().parent
    return [parts.clang(cfg), *words, '-iquote', beside, '-I', beside, '-c', source]


def run(cfg, log):
    parts.need(cfg)
    out, made = common.own(cfg, folder(cfg)), []
    if not cfg.dry_run:
        out.mkdir(parents=True, exist_ok=True)
        listing(cfg).unlink(missing_ok=True)
    for name, command in plain_commands(cfg).items():
        common.run(cfg, log, [*command, '-o', out / f'{name}.o'], cwd=None if cfg.dry_run else out, name='parts', quiet=True)
        made.append(('start', name, out / f'{name}.o'))
    if cfg.dry_run:
        log('would compile ' + ', '.join(place for _, _, place, _ in parts.DXVK_OBJECTS) + ' with DXVK\'s own commands')
        return
    made.append(('fg', 'amd-combined', parts.fsr_object(cfg)))
    for name, original, place, group in parts.DXVK_OBJECTS:
        common.run(cfg, log, [*dxvk_command(cfg, original, cfg.source_tree / place), '-o', out / f'{name}.o'], cwd=parts.dxvk_build(cfg), name='parts', quiet=True)
        made.append((group, name, out / f'{name}.o'))
    common.write_json(listing(cfg), {'objects': [dict(group=g, name=n, file=str(p), sha256=common.sha256(p)) for g, n, p in made]})
    log(f'{len(made)} objects')


def check(cfg):
    known = objects(cfg)
    if not known:
        return ['the single objects have not been compiled']
    wanted = {'radv_loader', 'spirv_mapping', 'util_log', 'amd-combined', *(o[0] for o in parts.DXVK_OBJECTS)}
    found = [f'{n}.o is not in the list' for n in sorted(wanted - {o['name'] for o in known})]
    return found + [f'{Path(o["file"]).name} is missing' for o in known if not Path(o['file']).is_file()]
