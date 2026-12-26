# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes the list that says which shaders each file of the game needs. The console reads it to make a match's shaders while the
match loads, and to prepare the most shared ones at its first start; without it some backgrounds stay black for a few seconds the first time.

Result: <output>/console-data/shadercache-scenes.bin, about 1.4 MB; it belongs beside shadercache-pacing.pak. Never pass it on.
"""
import json
import re

import shader_common as S
from common import Problem

NAME = "List each scene's shaders"


FORM = 2         # the number after "SSBUSCEN"; shaders/scene_index.py writes this form


def format_problem(p):
    """None, or that the port's source reads another form of the list than this stage writes."""
    reader = p.tree / 'runtime/gpu_scene_warm.h'
    if not reader.is_file():
        return None             # a source without the reader: the list is ignored by the console
    found = re.search(r'version\s*[!=]=\s*(\d+)', reader.read_text(encoding='utf-8', errors='replace'))
    if found and int(found[1]) != FORM:
        return f"the port's source reads form {found[1]} of the scene list, and this tool writes form {FORM}: the two do not belong together"
    return None


def inputs(cfg):
    p = S.Places(cfg)
    return [p.pack, p.programs, p.keys, p.extra, p.romfs, *p.images()]


def outputs(cfg):
    return [S.Places(cfg).scenes]


def run(cfg, log):
    p = S.Places(cfg)
    partial, facts = p.scenes.with_suffix('.partial'), p.shaders / 'scenes.json'
    command = [S.game_python(cfg), '-B', '-u', S.HERE / 'shaders/scene_index.py', p.tree / 'tools', p.modules, p.programs, p.keys, p.pack,
               p.extra, partial, facts]
    if cfg.dry_run:
        log(f'would run: {" ".join(map(str, command))}')
        return
    problem = S.python_problem(cfg) or format_problem(p)
    if problem:
        raise Problem(problem)
    S.need(inputs(cfg))
    S.run_logged(command, log)
    found = json.loads(facts.read_text(encoding='utf-8'))
    if not found['files'].get('materials') or not found['start']:
        raise Problem('the list has no materials or no shaders of the start; the game files could not be read as expected')
    partial.replace(p.scenes)
    S.write_record(p.record('s76'), inputs(cfg), **{k: found[k] for k in ('files', 'programs', 'start', 'prepare')}, sizes=S.sizes(p.scenes))


def check(cfg):
    p = S.Places(cfg)
    problems = S.record_problems(p.record('s76'), inputs(cfg), outputs(cfg))
    if not problems and p.scenes.open('rb').read(8) != b'SSBUSCEN':
        problems = ['this is not a scene list']
    return problems
