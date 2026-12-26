# SPDX-License-Identifier: GPL-3.0-or-later
"""The single objects beside the runtime and the libraries, compiled from source into work/parts.

All variants:   the loader of the Vulkan driver, two base classes of DXVK's shader compiler, the shader cache writer (two DXVK files)
4k120 as well:  the DXVK files with the frame generation, the second queue and the 120 Hz mode, and FSR 3.1 (copied from the libraries)

Where base_tree has an object of an earlier build, the log says whether the new one is the same to the byte.
"""
import json
import shlex
from pathlib import Path

import common
import parts
from common import Problem

NAME = 'Compile the loader, the changed DXVK files and the frame generation parts'
OPTIONS = ('variant', 'libraries', 'deps', 'dxvk', 'base_tree')
# The object of an earlier build in base_tree, to compare with
EARLIER = {'radv_loader': 'radv_loader.o', 'spirv_mapping': 'probe-dxvk/spirv_mapping.o', 'util_log': 'probe-dxvk/util_log.o',
           'interop37': f'{parts.AA}/interop37.o', 'cs37': f'{parts.AA}/cs37.o', 'queue40': f'{parts.AA}/queue40.o',
           'dxvk_adapter': 'probe-async-aa/dxvk_adapter.o', 'dxvk_image': 'probe-async-aa/dxvk_image.o',
           'presentation-probe': 'size-review/pacing/scan-test/presentation-probe.o'}
CALL = ('import runpy, sys; from pathlib import Path; '
        'print(*runpy.run_path(sys.argv[1])["compile_objects"](Path(sys.argv[2])), sep="\\n")')


def folder(cfg):
    return cfg.work / 'parts'


def listing(cfg):
    return folder(cfg) / f'parts-{cfg.variant}.json'


def changed(cfg):
    """The changed DXVK files of this variant."""
    return [o for o in parts.DXVK_OBJECTS if cfg.fg or not o[4]]


def plain_sources(cfg):
    spirv = parts.dxvk(cfg) / 'subprojects/dxbc-spirv'
    return {'radv_loader': cfg.base_tree / 'SSBU/tests/ps5-render/radv_loader.cpp', 'spirv_mapping': spirv / 'spirv/spirv_mapping.cpp', 'util_log': spirv / 'util/util_log.cpp'}


def inputs(cfg):
    if not cfg.base_tree:
        return []
    found = [*plain_sources(cfg).values(), parts.library_tree(cfg) / parts.CACHE_SCRIPT]
    if cfg.fg:
        found.append(parts.library_tree(cfg) / parts.FSR_OBJECT)
        for name, *_ in changed(cfg):
            try:
                found.append(parts.dxvk_source(cfg, name)[0])
            except Problem:
                pass                    # run and check say it
    return found


def outputs(cfg):
    return [listing(cfg)]


def objects(cfg):
    """[(name, path)] in link order: (before the FSR layer, FSR layer, cache writer)"""
    known = common.read_json(listing(cfg)) or {}
    return known.get('objects', [])


def plain_commands(cfg):
    inc, dx = parts.sdk(cfg) / 'include', parts.dxvk(cfg)
    base = [parts.clang(cfg), '-target', 'x86_64-sie-ps5', '-isystem', inc / 'c++/v1', '-isystem', inc]
    spirv = dx / 'subprojects/dxbc-spirv'
    both = ['-fPIC', '-femulated-tls', '-O2', '-fno-stack-protector', '-fno-plt', '-fvisibility-nodllstorageclass=default', '-std=c++17', '-frtti',
            '-I', spirv, '-I', dx / 'include/spirv/include']        # with run-time type information, which DXVK's derived classes need
    source = plain_sources(cfg)
    return {'radv_loader': [*base, '-I', dx / 'include/vulkan/include', '-std=c++20', '-fvisibility=hidden', '-O2', '-fPIC', '-femulated-tls', '-c', source['radv_loader']],
            'spirv_mapping': [*base, *both, '-c', source['spirv_mapping']], 'util_log': [*base, *both, '-c', source['util_log']]}


def dxvk_command(cfg, original, source):
    """DXVK's own command for one of its files, for another source."""
    build = parts.library_tree(cfg) / 'dxvk-build'
    entries = [e for e in json.loads((build / 'compile_commands.json').read_text(encoding='utf-8')) if e['file'].replace('\\', '/').endswith('/' + original)]
    if len(entries) != 1:
        raise Problem(f'{build / "compile_commands.json"} has {len(entries)} entries for {original}')
    words = shlex.split(entries[0]['command'])
    beside = (build / entries[0]['file']).resolve().parent
    return [parts.clang(cfg), *words[1:words.index('-MD')], '-iquote', beside, '-I', beside, '-c', source], build


def compare(cfg, name, file, log):
    earlier = cfg.base_tree / EARLIER[name] if name in EARLIER else None
    if earlier and earlier.is_file():
        same = earlier.read_bytes() == file.read_bytes()
        log(f'{name}.o: ' + ('the same as in the earlier build' if same else 'differs from the earlier build'))


def run(cfg, log):
    parts.need(cfg)
    out, made = common.own(cfg, folder(cfg)), []
    if not cfg.dry_run:
        out.mkdir(parents=True, exist_ok=True)
        listing(cfg).unlink(missing_ok=True)
    borrowed = []
    for name, command in plain_commands(cfg).items():
        common.run(cfg, log, [*command, '-o', out / f'{name}.o'], cwd=None if cfg.dry_run else out, name='parts', quiet=True)
        made.append(('start', name, out / f'{name}.o'))
    if cfg.fg:
        fsr = parts.library_tree(cfg) / parts.FSR_OBJECT
        if cfg.dry_run:
            log(f'would copy {fsr}')
        else:
            common.write_new(out / 'amd-combined.o', fsr.read_bytes())
        if cfg.libraries == 'ready':
            borrowed.append('amd-combined.o (ready-made; libraries = "build" makes it from AMD\'s source)')
        made.append(('fg', 'amd-combined', out / 'amd-combined.o'))
        for name, original, places, *_ in changed(cfg):
            try:
                source, loan = parts.dxvk_source(cfg, name)
            except Problem:
                if not cfg.dry_run or cfg.source_tree.is_dir():
                    raise
                source, loan = cfg.source_tree / places[0], False       # s45 has not unpacked the source yet
            if loan:
                borrowed.append(f'the source of {name}, from base_tree')
            command, build = dxvk_command(cfg, original, source)
            common.run(cfg, log, [*command, '-o', out / f'{name}.o'], cwd=build, name='parts', quiet=True)
            made.append(('fg', name, out / f'{name}.o'))
    script = parts.library_tree(cfg) / parts.CACHE_SCRIPT
    borrowed.append('the shader cache writer (hitch54_dxvk.py), from base_tree')
    if cfg.dry_run:
        common.run(cfg, log, [cfg.python, '-c', CALL, script, out])
        log('borrowed: ' + '; '.join(borrowed))
        return
    before = {p for p in out.glob('hitch54-*.o')}
    for file in before:
        file.unlink()
    common.run(cfg, log, [cfg.python, '-c', CALL, script, out], cwd=out, name='parts', quiet=True)
    cache = sorted(out.glob('hitch54-*.o'), reverse=True)           # util_file, then dxvk_shader_cache: the order of the first builds
    if len(cache) != 2:
        raise Problem(f'{script.name} made {len(cache)} objects, not 2')
    made += [('cache', p.stem, p) for p in cache]
    for _, name, file in made:
        if name != 'amd-combined':
            compare(cfg, name, file, log)
    for text in borrowed:
        log('borrowed: ' + text)
    common.write_json(listing(cfg), {'variant': cfg.variant, 'borrowed': borrowed,
                                     'objects': [dict(group=g, name=n, file=str(p), sha256=common.sha256(p)) for g, n, p in made]})
    log(f'{len(made)} objects')


def check(cfg):
    known = objects(cfg)
    if not known:
        return ['the single objects have not been compiled']
    wanted = {'radv_loader', 'spirv_mapping', 'util_log', *({'amd-combined', *(o[0] for o in changed(cfg))} if cfg.fg else ())}
    found = [f'{n}.o is not in the list' for n in sorted(wanted - {o['name'] for o in known})]
    return found + [f'{Path(o["file"]).name} is missing' for o in known if not Path(o['file']).is_file()]
