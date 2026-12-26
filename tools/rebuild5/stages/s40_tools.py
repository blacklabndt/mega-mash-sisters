# SPDX-License-Identifier: GPL-3.0-or-later
"""Are the tools there, and are they the ones the build was made with? Downloads and installs nothing. Writes work/tools.json."""
import re
import sys
from pathlib import Path

import common
import parts
from common import Problem

MESON_NINJA = ('1.12.1', '1.13.2')
NAME = 'Check the compiler, the PS5 SDK and the other tools'
OPTIONS = ('package', 'deps', 'python')


def report(cfg):
    return cfg.work / 'tools.json'


def inputs(cfg):
    return [cfg.file]


def outputs(cfg):
    return [report(cfg)]


def about(tool):
    return f'Purpose: {tool.what}. Source: {tool.origin}. Licence: {tool.licence}. You install it yourself: README.md says how'


def look(cfg):
    """Quick: only whether the files are there."""
    try:
        parts.need(cfg)
    except Problem as error:
        return [str(error)]
    found = []
    for tool in parts.installed(cfg):
        if not tool.files:
            found.append(f'{tool.name}: "{tool.key}" is not set in {cfg.file.name}. {about(tool)}')
        missing = [f for f in tool.files if not f.exists()]
        if missing:
            more = f' (and {len(missing) - 1} more)' if len(missing) > 1 else ''
            found.append(f'{tool.name}: {missing[0]}{more} is missing. {about(tool)}')
    return found


def versions(cfg):
    """(problems, facts): the slower look at versions and hashes."""
    bad, facts = [], {}
    text = common.output_of([parts.clang(cfg), '--version']).splitlines()[0]
    facts['clang'] = text
    if '18.1.8' not in text:
        bad.append(f'the compiler is "{text}"; the port was made with 18.1.8, and its options are not tried with another')
    code = 'import sys, PIL; print(sys.version.split()[0], PIL.__version__, sys.version_info >= (3, 12))'
    try:
        python, pillow, good = common.output_of([cfg.python, '-c', code]).split()
        facts |= {'python': python, 'pillow': pillow}
        if good != 'True':
            bad.append(f'Python is {python}; 3.12 or later is needed')
    except Problem as error:
        bad.append(f'Python with the module Pillow is needed (it draws the letters of the overlay): {error}')
    code = 'import mesonbuild.coredata as m, ninja; print(m.version, ninja.__version__)'
    try:
        facts['meson'], facts['ninja'] = common.output_of([cfg.python, '-c', code]).split()
        if (facts['meson'], facts['ninja']) != MESON_NINJA:
            bad.append(f'warning: Meson {facts["meson"]} and Ninja {facts["ninja"]} are not the tried ones, {MESON_NINJA[0]} and {MESON_NINJA[1]}')
    except Problem as error:
        bad.append(f'Python with the modules meson and ninja is needed (they build DXVK): python -m pip install meson=={MESON_NINJA[0]} ninja=={MESON_NINJA[1]} ({error})')
    try:
        facts['git'] = common.output_of([cfg.git, '--version']).strip()
    except Problem as error:
        bad.append(f'Git is needed: {error}')
    facts['python of this tool'] = sys.version.split()[0]
    revision = (parts.vulkan(cfg) / 'REVISION').read_text().split()[0]
    facts['PS5_Vulkan'] = revision
    if revision != parts.VULKAN_REVISION:
        bad.append(f'warning: PS5_Vulkan is at {revision[:12]}, not at the {parts.VULKAN_REVISION[:12]} of the reference')
    prx = parts.vulkan(cfg) / 'runtime/libc.prx'
    facts['libc.prx'] = common.sha256(prx)
    if facts['libc.prx'] != parts.LIBC_SHA256:
        bad.append(f'{prx} is not the published file: its SHA-256 is {facts["libc.prx"][:12]}..., not {parts.LIBC_SHA256[:12]}...')
    origin = (parts.radv(cfg).parent.parent / 'PROVENANCE.txt').read_text()
    revision, wanted = (re.search(p, origin) for p in (r'revision: (\w+)', r'archive sha256: (\w+)'))
    facts['RADV'] = common.sha256(parts.radv(cfg))
    if not wanted or facts['RADV'] != wanted[1]:
        bad.append(f'{parts.radv(cfg).name} does not have the hash that its PROVENANCE.txt records')
    if not revision or revision[1] != parts.RADV_REVISION:
        bad.append(f'warning: RADV is another revision than {parts.RADV_REVISION[:12]}, that of the reference')
    return bad, facts


def run(cfg, log):
    problems = look(cfg)
    for text in problems:
        log('missing: ' + text)
    if problems:
        raise Problem(f'{len(problems)} tools are missing or not complete')
    for tool in parts.installed(cfg):
        log(f'found: {tool.name} ({tool.licence})')
    if cfg.dry_run:
        log('would compare versions and hashes, and write ' + str(report(cfg)))
        return
    problems, facts = versions(cfg)
    for text in problems:
        log(text)
    if [p for p in problems if not p.startswith('warning: ')]:
        raise Problem('a tool is not the right one')
    common.write_json(report(cfg), {'facts': facts, 'warnings': problems,
                                    'tools': [{'name': t.name, 'what': t.what, 'origin': t.origin, 'licence': t.licence, 'who': t.who} for t in parts.tools(cfg)]})


def check(cfg):
    problems = look(cfg)
    if not problems and not report(cfg).is_file():
        problems.append('versions and hashes have not been compared yet')
    return problems
