# SPDX-License-Identifier: GPL-3.0-or-later
"""Optional: one fake-signed package (.pkg) of the application folder, in output/package. It runs last, after the shader stages.

Off unless the toml says package = true. A package holds the game's translated code and its data: it is for the person who made it and must
never be passed on. It carries debug values, not retail keys, so only a console with homebrew enabled installs it.
The package maker reads those values itself, from the file named by package_keys or from its own folder. This stage only passes the path on.
"""
import common
import parts
from common import Problem

NAME = 'Make an installable package (optional)'
OPTIONS = ('package', 'package_full', 'title_id', 'title_name', 'variant')


def app_record(cfg):
    return common.read_json(cfg.output / 'staged.json') or {}


def folder(cfg):
    """One folder for each program, because the package maker never writes over a package."""
    return cfg.output / 'package' / (app_record(cfg).get('eboot_sha256', 'not-made')[:12] + ('-full' if cfg.package_full else '-program'))


def inputs(cfg):
    return [cfg.app] if cfg.package else []


def outputs(cfg):
    return [folder(cfg) / 'package.report.json'] if cfg.package else []


def run(cfg, log):
    if not cfg.package:
        log('package is off in the toml: nothing to do')
        return
    cfg.need('package_tool')
    if not cfg.package_tool.is_file():
        raise Problem(f'package_tool {cfg.package_tool} is missing')
    if cfg.package_keys and not cfg.package_keys.is_file():
        raise Problem('the file named by package_keys is missing')
    out = common.own(cfg, folder(cfg))
    if not cfg.dry_run:
        if not (cfg.app / 'eboot.bin').is_file():
            raise Problem('there is no application folder yet; stage s60 makes it')
        if common.sha256(cfg.app / 'eboot.bin') != app_record(cfg).get('eboot_sha256'):
            raise Problem('eboot.bin is not the file that staged.json describes; run stage s60 again')
        old = sorted(out.glob('*.pkg'))
        if old:
            raise Problem(f'{old[0]} is there already and nothing is written over. Move it away or delete it, then run this stage again')
    argv = [cfg.python, '-u', cfg.package_tool, '--app', cfg.app, '--out', out, '--keep-free', cfg.package_keep_free]
    argv += ['--full'] if cfg.package_full else []
    argv += ['--keys', cfg.package_keys] if cfg.package_keys else []
    common.run(cfg, log, argv, name='package')
    if not cfg.dry_run:
        for file in sorted(out.glob('*.pkg')):
            log(f'{file} ({file.stat().st_size:,} bytes). Never share it: it holds the game')


def check(cfg):
    if not cfg.package:
        return []
    known = common.read_json(folder(cfg) / 'package.report.json')
    packages = sorted(folder(cfg).glob('*.pkg'))
    if not known or len(packages) != 1:
        return ['the package has not been made']
    if packages[0].stat().st_size != known['size'] or known['eboot'] != app_record(cfg).get('eboot_sha256'):
        return ['the package is not the one its report describes']
    return []
