# SPDX-License-Identifier: GPL-3.0-or-later
"""The game files to the program, the fonts, the game's data, the DLC list and the 98 fighter modules, in dump/ of the game tree.

It is the port's own tools/build_game.py --prepare-only, with the options of the recorded run:
    dump/exefs              main, main.npdm, rtld, sdk, subsdk0 of 13.0.5
    dump/fonts              11 fonts out of the firmware
    dump/modules            the data in three layers: romfs.layers (the map), base-<title>.nca (the base's data, decrypted) and
                            romfs_patch.bin (the update's), named by romfs.cfg; aoc.cfg lists the DLC
    dump/nro                98 fighter modules out of the game's data, and bases.txt with their addresses

SSBU_DISCORD=0 keeps the tool from downloading anything. A finished part is not made again: an interrupted run carries on. The keys are read
in place, not copied. About 70 seconds and 18.4 GB in the recorded run.
"""
import re

import common
import inputs_common as ic
from common import Problem

NAME = 'Unpack the game'
OPTIONS = ('game_base', 'game_update', 'game_dlc', 'firmware', 'game_tree')
PROGRAM = ('main', 'main.npdm', 'rtld', 'sdk', 'subsdk0')


def inputs(cfg):
    return [ic.inputs_record(cfg)]


def outputs(cfg):
    return [ic.unpacked_record(cfg)] if ic.ours(cfg, cfg.game_tree) else []


def layers(cfg):
    """The three files that romfs.cfg names, looked for beside it, so that a moved work folder still counts."""
    file = ic.dump(cfg) / 'modules/romfs.cfg'
    if not file.is_file():
        raise Problem('the game is not unpacked yet')
    mode, *names = file.read_text(encoding='utf-8').splitlines()
    if mode != 'layered' or len(names) != 3:
        raise Problem(f'{file} does not name three layers: the update was not applied over the base')
    found = [file.parent / re.split(r'[\\/]', n)[-1] for n in names]
    for part in found:
        if not part.is_file() or not part.stat().st_size:
            raise Problem(f'{part} is missing')
    if (file.parent / 'romfs.crypt').exists():
        raise Problem('the game\'s data are still encrypted (dump/modules/romfs.crypt). The finished title could not read them')
    return found


def check(cfg):
    dump, known = ic.dump(cfg), ic.expected()
    absent = [n for n in PROGRAM if not (dump / 'exefs' / n).is_file()]
    if absent:
        return ['the game is not unpacked yet' if len(absent) == len(PROGRAM) else f'dump/exefs/{absent[0]} is missing']
    if ic.build_id(dump / 'exefs/main') != ic.MAIN_BUILD_ID:
        return [f'the unpacked program is not that of version {ic.REQUIRED}']
    try:
        parts = layers(cfg)
    except Problem as error:
        return [str(error)]
    found = []
    names = ic.fighter_names(cfg)
    if len(names) != ic.FIGHTERS:
        found.append(f'{len(names)} fighter modules in dump/nro, not {ic.FIGHTERS}')
    if not (dump / 'nro/bases.txt').is_file():
        found.append('dump/nro/bases.txt is missing')
    fonts = len(list((dump / 'fonts').glob('*.bfttf')))
    if fonts != ic.FONTS:
        found.append(f'{fonts} fonts in dump/fonts, not {ic.FONTS}. The firmware folder is not complete, or the keys are older than the firmware')
    version = cfg.game_tree / 'version.txt'
    if not version.is_file() or version.read_text(encoding='utf-8').split('\n')[0].strip() != ic.REQUIRED:
        found.append('the unpacking did not reach its end')
    for name, size in known.get('sizes', {}).items():
        file = dump / name
        if file.is_file() and file.stat().st_size != size:
            found.append(('warning: ' if name.startswith('modules/') else '') + f'dump/{name} has {file.stat().st_size:,} bytes; the recorded run had {size:,}')
    if len({p.name for p in parts}) != 3:
        found.append('romfs.cfg names a layer twice')
    if cfg.game_dlc and not dlc_count(cfg):
        found.append('dump/modules/aoc.cfg lists no DLC')
    return found


def dlc_count(cfg):
    file = ic.dump(cfg) / 'modules/aoc.cfg'
    return sum(l[:1].isdigit() for l in file.read_text(encoding='utf-8').splitlines()) if file.is_file() else 0


def run(cfg, log):
    ic.must_be_ours(cfg, cfg.game_tree, 'game_tree')
    ic.no_strays()
    keys, dump = ic.keys_folder(cfg), ic.dump(cfg)
    env = {**ic.vc_environment(cfg, log)}
    argv = [ic.game_python(cfg), '-u', 'tools/build_game.py', '--game', ic.game_files(cfg), '--keys', keys, '--firmware', cfg.firmware, '--no-input', '--prepare-only']
    if cfg.dry_run:
        log('with ' + ', '.join(f'{k}={v}' for k, v in env.items() if k in ('SSBU_CLANG', 'SSBU_DISCORD', 'SSBU_COMPILER_CHECK_SOFT', 'CL')))
        return common.run(cfg, log, argv, cwd=cfg.game_tree, env=env)
    if not (cfg.game_tree / argv[2]).is_file():
        raise Problem('the port\'s source is not there yet: run s45 first')
    here = sum(p.stat().st_size for p in dump.rglob('*') if p.is_file()) if dump.is_dir() else 0
    ic.room(cfg, 's20', here)
    # the list of the DLC is made again each time, or the tool would keep contents that are no longer in the folder
    for name in ('aoc.cfg', 'aoc.none'):
        (dump / 'modules' / name).unlink(missing_ok=True)
    try:
        common.run(cfg, log, argv, cwd=cfg.game_tree, env=env, name='unpack')
    except Problem as error:
        if (dump / 'game_source.txt').is_file():
            raise Problem(f'{error}. If you changed the game files since the last run, delete {dump} and run this again') from None
        raise
    wrong = verify(cfg, log)
    if wrong:
        raise Problem(wrong)
    log(f'{len(ic.fighter_names(cfg))} fighter modules, {dlc_count(cfg)} DLC contents')
    common.write_json(ic.unpacked_record(cfg), dict(version=ic.REQUIRED, dlc=dlc_count(cfg), layers=[[p.name, p.stat().st_size] for p in layers(cfg)]))


def verify(cfg, log):
    """Everything that becomes code must be the recorded run's to the byte: the wraps, the levels and the shared code were made for it."""
    known = ic.expected().get('sha256', {})
    if not known:
        log('warning: expected-inputs.json is missing, nothing was compared')
        return None
    names = [n for n in known if n.startswith(('exefs/', 'nro/'))]
    for name in names:
        file = ic.dump(cfg) / name
        if not file.is_file():
            return f'dump/{name} was not made'
        if common.sha256(file) != known[name]:
            return f'dump/{name} is not the one of {ic.REQUIRED}. Game files with mods in them cannot be used here'
    log(f'the program and the fighter modules are those of the recorded run ({len(names)} files)')
    return None
