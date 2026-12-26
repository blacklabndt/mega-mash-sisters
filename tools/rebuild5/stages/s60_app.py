# SPDX-License-Identifier: GPL-3.0-or-later
"""The application folder output/<title_id>: the program with a fake signature, param.json, the picture, libc.prx and the game's data.

The game's data are hard links to the unpacked game in the work folder (copies if output is on another drive). Never edit them.
Shaders are not put in here; the stages after s70 make them.
"""
import datetime
import json
import re
import shutil
import struct
from pathlib import Path

import common
import parts
from common import Problem

NAME = 'Put the application folder together'
OPTIONS = ('variant', 'title_id', 'title_name', 'icon', 'data_folder')
# Title ids of other homebrew. A title with the same id would take its place on the console.
TAKEN = {'PPSA99002', 'PPSA99008', 'PPSA99010', 'PPSA99014', 'PPSA99015', 'PPSA99100', 'PPSA99130', 'PPSA99169', 'PPSA99288', 'PPSA99988', 'PPSA99996',
         'PPSA99997', 'PPSA99998', 'PPSA99999'}
RELOCS, FONTS, LAYERS = 101, 11, 3


def record(cfg):
    return cfg.output / 'staged.json'


def icon(cfg):
    """The person's own picture, else the project's own logo from the port's source."""
    return cfg.icon or cfg.source_tree / 'ssbu-recomp/media/opensmash_icon_512.png'


def inputs(cfg):
    return [cfg.link_folder / 'link.json', cfg.link_folder / 'eboot.elf', cfg.game_tree / 'dump/modules/romfs.cfg']


def outputs(cfg):
    return [cfg.app / 'eboot.bin', record(cfg)]


def title_problems(cfg):
    found = []
    if not re.fullmatch(r'PPSA\d{5}', cfg.title_id):
        found.append(f'title_id "{cfg.title_id}" has to be PPSA and five digits')
    elif cfg.title_id in TAKEN:
        found.append(f'title_id {cfg.title_id} is that of another homebrew title; choose another number')
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9 ._-]{0,39}', cfg.title_name):
        found.append('title_name has to be 1 to 40 letters, digits, spaces, ".", "_" or "-"')
    file = icon(cfg)
    if cfg.icon or file.is_file():
        head = file.open('rb').read(24) if file.is_file() else b''
        if head[:8] != b'\x89PNG\r\n\x1a\n' or struct.unpack('>II', head[16:24]) != (512, 512):
            found.append(f'{file} is ' + ('not a PNG picture of 512 by 512 pixels' if head else 'missing'))
    return found


def param_json(cfg, date):
    """The title's description for the console.

    From new-title.py of PS5_VulkanTemplate (github.com/mihawk-99/PS5_VulkanTemplate), Copyright (C) 2026 Mihawk, MIT licence:
    Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions: The above
    copyright notice and this permission notice shall be included in all copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS",
    WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
    NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
    CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE."""
    label = re.sub(r'[^A-Z0-9]', '', cfg.title_name.upper())[:16].ljust(16, '0')
    return dict(sorted({
        'ageLevel': {'default': 0}, 'applicationCategoryType': 0, 'applicationDrmType': 'free', 'attribute': 0, 'attribute2': 0,
        'attribute3': 64 if cfg.fg else 0,                          # 64: the title may put out 120 Hz
        'conceptId': cfg.title_id[4:], 'contentBadgeType': 1, 'contentId': f'UP9000-{cfg.title_id}_00-{label}', 'contentVersion': '01.000.000',
        'downloadDataSize': 256, 'gameIntent': {'permittedIntents': [{'intentType': 'launchActivity'}]},
        'kernel': {'flexibleMemorySize': 1024 << 20},               # 1 GiB, the most that the console gives
        'localizedParameters': {'defaultLanguage': 'en-US', 'en-US': {'titleName': cfg.title_name}}, 'masterVersion': '01.00',
        'pubtools': {'creationDate': f'{date} 00:00:00', 'loudnessSnd0': '-28.00', 'toolVersion': '2.00'},
        'requiredSystemSoftwareVersion': '0x0000000000000000', 'sdkVersion': '0x0000000000000000', 'titleId': cfg.title_id, 'versionFileUri': ''}.items()))


def game_files(cfg):
    """[(file, place below the application folder)] and the text of romfs.cfg."""
    source = cfg.game_tree / 'dump/modules'
    if (source / 'romfs.crypt').exists():
        raise Problem('the game\'s image is still encrypted (romfs.crypt); it has to be unpacked with your keys first')
    if not (source / 'romfs.cfg').is_file():
        raise Problem(f'{source / "romfs.cfg"} is missing: unpack the game first')
    mode, *layers = (source / 'romfs.cfg').read_text(encoding='utf-8').splitlines()
    layers = [Path(l) for l in layers if l]
    if mode != 'layered' or len(layers) != LAYERS or any(not p.is_file() or not p.parent.samefile(source) for p in layers):
        raise Problem(f'{source / "romfs.cfg"} does not name {LAYERS} files beside it')
    relocs, fonts = sorted(source.glob('*.reloc.bin')), sorted((cfg.game_tree / 'dump/fonts').glob('*.bfttf'))
    if len(relocs) != RELOCS or len(fonts) != FONTS:
        raise Problem(f'there are {len(relocs)} module images and {len(fonts)} fonts, not {RELOCS} and {FONTS}: unpack the game again')
    dlc = [source / 'aoc.cfg'] if (source / 'aoc.cfg').is_file() else []
    found = [(p, f'data/dump/modules/{p.name}') for p in [*layers, *relocs, *dlc]] + [(p, f'data/dump/fonts/{p.name}') for p in fonts]
    return found, 'layered\n' + ''.join(f'/app0/data/dump/modules/{p.name}\n' for p in layers)


def run(cfg, log):
    if problems := title_problems(cfg):
        raise Problem('; '.join(problems))
    app, tool = common.own(cfg, cfg.app), parts.native_tool(cfg)
    program, new = cfg.link_folder / 'eboot.elf', cfg.output / f'{cfg.title_id}.eboot.new'
    sign = [tool, 'self', '--sign', '--in', program, '--out', new, '--magic', '0x1D3D154F']      # a fake signature: only a console with homebrew enabled takes it
    look = [tool, 'self', '--inspect', '--file', new]
    prx = parts.vulkan(cfg) / 'runtime/libc.prx'
    if cfg.dry_run:
        common.run(cfg, log, sign)
        common.run(cfg, log, look)
        log(f'would copy {prx} and {icon(cfg)}')
        log('would write param.json: ' + json.dumps(param_json(cfg, '2000-01-01')))
        try:
            files, _ = game_files(cfg)
            log(f'would link {len(files)} files of the game, {sum(p.stat().st_size for p, _ in files):,} bytes')
        except Problem as error:
            log(f'not possible yet: {error}')
        return
    linked = common.read_json(cfg.link_folder / 'link.json')
    if not linked or linked['fg'] != cfg.fg or linked.get('autotest') or linked['program_bytes'] != program.stat().st_size:
        raise Problem(f'work/{cfg.link_folder.name} does not hold a finished program of this variant')
    if problem := common.too_large(common.load_size(program)):
        raise Problem(problem)
    files, layers = game_files(cfg)
    if not app.parent.exists() or app.parent.stat().st_dev != program.stat().st_dev:
        app.parent.mkdir(parents=True, exist_ok=True)
        need = sum(p.stat().st_size for p, _ in files) + (2 << 30)
        if app.parent.stat().st_dev != files[0][0].stat().st_dev and shutil.disk_usage(app.parent).free < need:
            raise Problem(f'the output folder is on another drive and needs {need / 1e9:.0f} GB free there')
    (app / 'sce_sys').mkdir(parents=True, exist_ok=True)
    (app / 'sce_module').mkdir(exist_ok=True)
    record(cfg).unlink(missing_ok=True)
    common.run(cfg, log, sign, name='app', quiet=True)
    common.run(cfg, log, look, name='app', quiet=True)
    if common.sha256(prx) != parts.LIBC_SHA256:
        raise Problem(f'{prx} is not the published file')
    shutil.copyfile(prx, app / 'sce_module/libc.prx')
    shutil.copyfile(icon(cfg), app / 'sce_sys/icon0.png')
    date = (linked.get('source_date') or datetime.date.today().isoformat())[:10]        # the day of the source, so that the same input gives the same file
    common.write_new(app / 'sce_sys/param.json', json.dumps(param_json(cfg, date), indent=2) + '\n')
    for file, place in files:
        common.link_or_copy(file, app / place)
    common.write_new(app / 'data/dump/modules/romfs.cfg', layers)
    new.replace(app / 'eboot.bin')
    here = sorted(p for p in app.rglob('*') if p.is_file())
    wanted = {'eboot.bin', 'sce_module/libc.prx', 'sce_sys/icon0.png', 'sce_sys/param.json', 'data/dump/modules/romfs.cfg', *(p for _, p in files)}
    spare = [n for p in here if (n := p.relative_to(app).as_posix()) not in wanted]
    if spare:
        log(f'{len(spare)} more files are in the folder, put there by a later stage or an earlier build: ' + ', '.join(spare[:4]))
    aoc = app / 'data/dump/modules/aoc.cfg'
    facts = dict(title_id=cfg.title_id, title_name=cfg.title_name, variant=cfg.variant, eboot_sha256=common.sha256(app / 'eboot.bin'),
                 eboot_bytes=(app / 'eboot.bin').stat().st_size, load_bytes=linked['load_bytes'], files=len(here), bytes=sum(p.stat().st_size for p in here),
                 dlc=sum(l[:1].isdigit() for l in aoc.read_text(encoding='utf-8').splitlines()) if aoc.is_file() else 0,
                 source_commit=linked.get('source_commit'), data_folder=cfg.data_folder)
    common.write_json(record(cfg), facts)
    log(f'{len(here)} files, {facts["bytes"]:,} bytes in {app}')
    log(f'eboot.bin {facts["eboot_sha256"]}')


def check(cfg):
    problems = title_problems(cfg)
    if problems:
        return problems
    known = common.read_json(record(cfg))
    if not known or not (cfg.app / 'eboot.bin').is_file():
        return ['the application folder has not been made']
    if (known['title_id'], known['title_name'], known['variant']) != (cfg.title_id, cfg.title_name, cfg.variant):
        return [f'the application folder is of {known["title_id"]} "{known["title_name"]}", {known["variant"]}']
    if (cfg.app / 'eboot.bin').stat().st_size != known['eboot_bytes']:
        return ['eboot.bin is not the file that staged.json describes']
    missing = [n for n in ('sce_module/libc.prx', 'sce_sys/icon0.png', 'sce_sys/param.json', 'data/dump/modules/romfs.cfg') if not (cfg.app / n).is_file()]
    return [f'the application folder has no {missing[0]}'] if missing else []
