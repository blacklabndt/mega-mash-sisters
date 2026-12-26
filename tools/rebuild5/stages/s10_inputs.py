# SPDX-License-Identifier: GPL-3.0-or-later
"""Are the game files the right ones: the base game, its update 13.0.5, the DLC packages, the keys and the firmware?

1. Every package has to be complete: its own table says how long it must be.
2. work/game-files gets hard links to exactly the files that the toml names (copies if they are on another drive), so that another update
   or another game beside them is never taken.
3. The port's tools/gamefiles.py reads the headers with your keys and says what each file is. That shows whether the keys fit.
4. Every part of the base, the update and the DLC is compared with its own checksum (verify_inputs, on by default; about 18 GB are read).

The result is work/inputs.json: names, sizes, versions and content ids. No key and nothing out of a key file is written or shown.
"""
import json

import common
import inputs_common as ic
from common import Problem

NAME = 'Check the game files'
OPTIONS = ('game_base', 'game_update', 'game_dlc', 'keys', 'firmware')
PACKAGES = ('.nsp', '.nsz', '.xci', '.nca')


def dlc_files(cfg):
    if not cfg.game_dlc:
        return []
    if cfg.game_dlc.is_file():
        return [cfg.game_dlc]
    if not cfg.game_dlc.is_dir():
        raise Problem(f'game_dlc: {cfg.game_dlc} does not exist. Name the folder with the DLC packages, or remove the line')
    return sorted(p for p in cfg.game_dlc.rglob('*') if p.is_file() and p.suffix.lower() in PACKAGES)


def wanted(cfg):
    """{place below work/game-files: the file}."""
    cfg.need('game_base', 'game_update')
    if cfg.game_base.name.lower() == cfg.game_update.name.lower():
        raise Problem('game_base and game_update have the same file name; they have to be two different files')
    found = {cfg.game_base.name: cfg.game_base, cfg.game_update.name: cfg.game_update}
    top = cfg.game_dlc if cfg.game_dlc and cfg.game_dlc.is_dir() else None
    for file in dlc_files(cfg):
        found['dlc/' + (file.relative_to(top).as_posix() if top else file.name)] = file
    return found


def facts(files):
    return {name: [str(f), f.stat().st_size, f.stat().st_mtime_ns] for name, f in files.items()}


def missing(cfg):
    """What can be said without reading more than the packages' tables."""
    found = []

    def ask(test):
        try:
            test()
        except (Problem, OSError, ValueError) as error:
            found.append(str(error))
    for name, what in (('game_base', 'the game itself (version 1.0.0)'), ('game_update', 'the update ' + ic.REQUIRED)):
        file = getattr(cfg, name)
        if not file:
            found.append(f'{name} is not set: name the package with {what}')
        elif not file.is_file():
            found.append(f'{name}: {file} does not exist. It has to be the package with {what}')
        else:
            ask(lambda: ic.package(file))
    ask(lambda: ic.keys_folder(cfg))
    if not cfg.firmware:
        found.append('firmware is not set: name the folder with your console\'s firmware (.nca files). The fonts come from it')
    elif not cfg.firmware.is_dir() or not any(p.name.lower().endswith('.nca') for p in cfg.firmware.iterdir()):
        found.append(f'firmware: there are no .nca files in {cfg.firmware}')
    ask(lambda: dlc_files(cfg))
    return found


def inputs(cfg):
    return [*wanted(cfg).values(), ic.keys_folder(cfg) / 'prod.keys']


def outputs(cfg):
    return [ic.inputs_record(cfg)]


def check(cfg):
    found = missing(cfg)
    if found:
        return found
    record, files = common.read_json(ic.inputs_record(cfg)), wanted(cfg)
    if not record:
        return ['the game files were not checked yet']
    if record.get('files') != facts(files):
        return ['the game files are not the ones that were checked']
    lost = [n for n in files if not (ic.game_files(cfg) / n).is_file()]
    if lost:
        return [f'{lost[0]} is missing in {ic.game_files(cfg)}']
    return ['warning: ' + w for w in record.get('warnings', [])]


def judge(scan, files, dlc):
    """(facts worth keeping, warnings) of the answer of tools/gamefiles.py, or Problem. Its texts about unreadable files are not passed on."""
    contents, unread, warnings = scan['contents'], scan['unread'], []
    closed = [n for n in files if any(u.startswith(n.split('/')[-1] + ':') for u in unread)]
    programs = {k: [c for c in contents if c['type'] == 'program' and c['app'] == ic.APP and c['kind'] == k] for k in ('base', 'update')}
    main = [n for n in closed if not n.startswith('dlc/')]
    if main or not contents:
        raise Problem(f'{" and ".join(main) or "the packages"} cannot be opened with these keys. The keys have to come from a console whose '
                      'firmware is at least as new as the package, and a package without its ticket needs title.keys too')
    if not programs['base']:
        others = sorted({c['app'] for c in contents if c['app'] != ic.APP})
        raise Problem('game_base is not Super Smash Bros. Ultimate' + (f' (it is the title {others[0]})' if others else ', or it has no program in it'))
    if not programs['update']:
        raise Problem(f'game_update is not an update of the game. It has to be the update {ic.REQUIRED}')
    update, base = programs['update'][0], programs['base'][0]
    if update['version'] != ic.UPDATE_VERSION:
        said = update.get('display_version') or (f'v{update["version"] >> 16}' if update['version'] is not None else 'of an unknown version')
        raise Problem(f'game_update is the update {said}. This tool needs {ic.REQUIRED} (v{ic.UPDATE_VERSION >> 16}), and no other')
    known = ic.expected().get('programs', {})
    for kind, record in (('base', base), ('update', update)):
        if known.get(kind) and record['content_id'] != known[kind]:
            warnings.append(f'the program in {record["container"] or record["name"]} is not the one of the recorded run (another edition, or repacked). '
                            'The next step says whether its result is the same')
    titles = {c['title_id'] for c in contents if c['kind'] == 'dlc' and c['app'] == ic.APP}
    if not dlc:
        warnings.append('no DLC packages: the added fighters, stages and costumes stay locked')
    elif not titles:
        raise Problem('game_dlc: none of the packages is DLC of this game')
    elif len(titles) < ic.DLC:
        warnings.append(f'{len(titles)} DLC contents; the recorded run had {ic.DLC}')
    if len(closed) > len(main):
        warnings.append(f'{len(closed) - len(main)} DLC packages cannot be opened with these keys and are left out')
    return dict(base=base['content_id'], update=update['content_id'], update_version=update['version'], dlc=len(titles)), warnings


def run(cfg, log):
    found = missing(cfg)
    if found:
        for text in found:
            log('missing: ' + text)
        raise Problem(found[0])
    ic.no_strays()
    files, keys = wanted(cfg), ic.keys_folder(cfg)
    for name, file in files.items():
        if name.startswith('dlc/'):
            ic.package(file)
    dlc, folder = len(files) - 2, ic.game_files(cfg)
    log(f'{cfg.game_base.name}, {cfg.game_update.name}, {dlc} DLC packages: complete by their tables')
    tool = cfg.game_tree / 'tools/gamefiles.py'
    verify = getattr(cfg, 'verify_inputs', True)
    if cfg.dry_run:
        log(f'would link {len(files)} files into {folder}')
        common.run(cfg, log, [ic.game_python(cfg), '-u', tool, folder, '--keys', keys, '--json'], cwd=cfg.game_tree)
        log('would compare every part of the packages with its checksum' if verify else 'verify_inputs is off: no checksums')
        return
    if not tool.is_file():
        raise Problem('the port\'s source is not there yet: run s45 first')
    try:
        common.output_of([ic.game_python(cfg), '-c', 'import Cryptodome.Cipher.AES'])
    except Problem:
        raise Problem(f'{ic.game_python(cfg)} does not run or has no pycryptodomex. Install it (python -m pip install pycryptodomex), or name another '
                      'Python as game_python') from None

    common.own(cfg, folder).mkdir(parents=True, exist_ok=True)
    for old in [p for p in folder.rglob('*') if p.is_file() and p.relative_to(folder).as_posix() not in files]:
        old.unlink()                    # a link of an earlier run; the file itself stays where it is
    for name, file in files.items():
        if file.stat().st_dev != cfg.work.stat().st_dev and file.stat().st_size > 1 << 30:
            log(f'{name} is on another drive and is copied')
        common.link_or_copy(file, folder / name)

    answer = common.output_of([ic.game_python(cfg), '-c', SCAN, cfg.game_tree / 'tools', folder, keys], cwd=cfg.game_tree)
    kept, warnings = judge(json.loads(answer), files, dlc)
    log(f'the game with its update {ic.REQUIRED} and {kept["dlc"]} DLC contents; the keys fit')
    if verify:
        for name, file in files.items():
            bad = ic.damaged(file, log)
            if bad:
                raise Problem(f'{file.name} is damaged or was changed: {bad[0]} does not have the content that its name says. Dump it again '
                              '(or set verify_inputs = false, if you know that it was repacked on purpose)')
        log('every part has its checksum')
    for text in warnings:
        log('warning: ' + text)
    common.write_json(ic.inputs_record(cfg), dict(files=facts(files), verified=bool(verify), warnings=warnings, **kept))


# tools/gamefiles.py ends with code 1 when it finds a problem; here its answer is wanted in every case, to say it in this tool's words.
SCAN = ('import json, sys; sys.dont_write_bytecode = True; sys.path.insert(0, sys.argv[1]); import gamefiles; '
        'print(json.dumps(gamefiles.scan(sys.argv[2], sys.argv[3], convert_nsz=False)))')
