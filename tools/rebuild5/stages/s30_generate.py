# SPDX-License-Identifier: GPL-3.0-or-later
"""The program and the fighter modules to C: tools/recomp.py all --generate-only, in build/ of the game tree.

101 modules, 1,578 files with their g_module.c, 6.2 GB. Also dump/modules/<module>.reloc.bin, the modules' images, which the title needs.
The C depends on the modules, on the translator in tools/ and on which functions runtime/*.c replaces or wraps (HLE, HLE_WRAP), and on
nothing else. The tool stamps every finished module (module.txt): an interrupted run carries on, and a change in the runtime that touches
none of those lines writes no C again. 610 seconds with 8 jobs in the recorded run.
"""
import common
import inputs_common as ic
from common import Problem

NAME = 'Translate the game\'s code to C'
OPTIONS = ('game_tree',)
TRANSLATOR = ('recomp', 'lift', 'lift_simd', 'a64', 'funcs', 'eh', 'nso', 'regcache', 'plugin_eh', 'modcache')


def inputs(cfg):
    tree = cfg.game_tree
    return [ic.unpacked_record(cfg), *(tree / 'tools' / f'{n}.py' for n in TRANSLATOR), tree / 'tools/hooks.txt', *sorted((tree / 'runtime').glob('*.c'))]


def outputs(cfg):
    return [ic.generated_record(cfg)] if ic.ours(cfg, cfg.game_tree) else []


def modules(cfg):
    return [*ic.BOOT, *ic.fighter_names(cfg)]


def bases(cfg):
    """{fighter module: its address, as bases.txt spells it}."""
    file = ic.dump(cfg) / 'nro/bases.txt'
    if not file.is_file():
        return {}
    return {l.split()[0]: (l.split()[1], l.split()[3]) for l in file.read_text(encoding='utf-8').splitlines() if len(l.split()) == 4}


def check(cfg):
    names = modules(cfg)
    if len(names) != len(ic.BOOT) + ic.FIGHTERS:
        return ['the game is not unpacked yet']
    placed, found = bases(cfg), []
    for name in names:
        folder = ic.c_folder(cfg, name)
        stamp = folder / 'module.txt'           # written when all of the module's C is there: build id, address, name, translator
        if not stamp.is_file():
            found.append(f'the C of {name} is not written yet')
            continue
        said = stamp.read_text(encoding='utf-8').split()
        if len(said) < 4 or said[2] != name or name in placed and (said[1].lower(), said[0]) != (placed[name][0].lower(), placed[name][1]):
            found.append(f'the C of {name} belongs to another version of that module')
            continue
        try:
            lost = [u for u in ic.manifest(folder) if not (folder / u).is_file()]
        except Problem as error:
            found.append(str(error))
            continue
        if lost:
            found.append(f'{folder / lost[0]} is missing')
        if not (ic.dump(cfg) / f'modules/{name}.reloc.bin').is_file():
            found.append(f'the image of {name} (dump/modules/{name}.reloc.bin) is missing')
    if len(found) > 3:
        found = [f'{len(found)} of {len(names)} modules are not translated, the first: {found[0]}']
    return found


def run(cfg, log):
    ic.must_be_ours(cfg, cfg.game_tree, 'game_tree')
    ic.no_strays()
    tree = cfg.game_tree
    argv = [ic.game_python(cfg), '-u', 'tools/recomp.py', 'all', ic.dump(cfg) / 'exefs', '--out', ic.build(cfg), '--jobs', cfg.jobs, '--generate-only']
    if cfg.dry_run:
        return common.run(cfg, log, argv, cwd=tree)
    if len(modules(cfg)) != len(ic.BOOT) + ic.FIGHTERS:
        raise Problem('the game is not unpacked yet: run s20 first')
    ready = 0
    for folder in (ic.c_folder(cfg, n) for n in modules(cfg)):
        stamp = folder / 'module.txt'
        if stamp.is_file():
            try:
                whole = all((folder / u).is_file() for u in ic.manifest(folder))
            except Problem:
                whole = False
            if whole:
                ready += 1
            else:                       # the tool looks only at the stamp: without it the module is written again
                stamp.unlink()
    if not ready:
        ic.room(cfg, 's30')
    log(f'{ready} of {len(modules(cfg))} modules have their C; about 10 minutes for all of them')
    common.run(cfg, log, argv, cwd=tree, env={'SSBU_DISCORD': '0'}, name='generate')
    units = {n: len(ic.manifest(ic.c_folder(cfg, n))) for n in modules(cfg)}
    known, said = ic.expected(), sum(units.values())
    for name, digest in known.get('sha256', {}).items():
        if name.endswith('.reloc.bin') and common.sha256(ic.dump(cfg) / name) != digest:
            raise Problem(f'dump/{name} is not the image of the recorded run')
    if known.get('c_files') and said != known['c_files']:
        log(f'warning: {said} C files; the recorded run had {known["c_files"]}. That is expected if the translator changed since')
    log(f'{len(units)} modules, {said} C files')
    common.write_json(ic.generated_record(cfg), dict(modules=units, files=said))
