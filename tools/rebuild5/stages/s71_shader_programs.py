# SPDX-License-Identifier: GPL-3.0-or-later
"""Collects the shader programs of the game: from data.arc (.eff, .nushdb and .arc files) and from the game's three executables.

Reads the unpacked game that the earlier stages made. Result: work/shaders/programs.pack. It holds game code: never pass it on.
"""
import re
import struct

import shader_common as S
from common import Problem

NAME = "Collect the game's shader programs"


def inputs(cfg):
    p = S.Places(cfg)
    return [p.romfs, *p.images()]


def outputs(cfg):
    return [S.Places(cfg).programs]


def run(cfg, log):
    p = S.Places(cfg)
    partial = p.programs.with_suffix('.partial')
    command = [S.game_python(cfg), '-B', '-u', S.HERE / 'shaders/find_programs.py', p.tree / 'tools', p.modules, partial]
    problem = S.python_problem(cfg)
    if cfg.dry_run:
        log(f'would run: {" ".join(map(str, command))}')
        log(problem or 'the Python for the game files has what it needs')
        log('would write about 0.66 GB')
        return
    if problem:
        raise Problem(problem)
    S.need(inputs(cfg))
    S.need_space(p.shaders, 1_000_000_000)
    said = []

    def tell(line):
        said.append(line)
        log(line)
    seconds = S.run_logged(command, tell)
    count = next((int(m[1]) for m in (re.match(r'(\d+) programs', line) for line in said) if m), None)
    if not count or struct.unpack('<4sI', partial.open('rb').read(8)) != (b'SAOT', count):
        raise Problem('the list of programs is not complete')
    if count != S.EXPECTED['programs']:
        log(f'note: 13.0.5 gave {S.EXPECTED["programs"]} programs before; another number means other game files or another source')
    partial.replace(p.programs)
    S.write_record(p.record('s71'), inputs(cfg), programs=count, seconds=round(seconds), sizes=S.sizes(p.programs))


def check(cfg):
    p = S.Places(cfg)
    return S.record_problems(p.record('s71'), inputs(cfg), outputs(cfg))
