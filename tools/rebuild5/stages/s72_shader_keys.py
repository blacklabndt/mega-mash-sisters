# SPDX-License-Identifier: GPL-3.0-or-later
"""Works out what the port calls each program (keys.exe) and which outputs of a vertex program a pixel program is drawn with.

Result: work/shaders/keys.txt, one line for each program.
"""
from collections import Counter

import shader_common as S
from common import Problem

NAME = 'Work out the names of the shaders'


def inputs(cfg):
    p = S.Places(cfg)
    return [p.programs, *p.deciding()]


def outputs(cfg):
    return [S.Places(cfg).keys]


def run(cfg, log):
    p = S.Places(cfg)
    if cfg.dry_run:
        log(f'would run: {p.tool("keys")} {p.programs}   (its output to {p.keys})')
        return
    S.need([*inputs(cfg), p.tool('keys')])
    partial = p.keys.with_suffix('.partial')
    seconds = S.run_logged([p.tool('keys'), p.programs], log, output=partial)
    rows = S.key_rows(partial.read_text())
    count = (S.read_record(p.record('s71')) or {}).get('programs')
    if count != len(rows) or any(len(r) != 11 or int(r[0]) != i for i, r in enumerate(rows)):
        raise Problem(f'keys.exe answered for {len(rows)} of {count} programs')
    states = Counter(r[4] for r in rows)
    log(f'{len(rows)} programs: ' + ', '.join(f'{n} {state}' for state, n in states.most_common()))
    if states['ok'] < 0.99 * len(rows):
        raise Problem('more than 1 of 100 programs cannot be used; the translator does not fit this game version')
    partial.replace(p.keys)
    S.write_record(p.record('s72'), inputs(cfg), states=states, seconds=round(seconds), sizes=S.sizes(p.keys))


def check(cfg):
    p = S.Places(cfg)
    return S.record_problems(p.record('s72'), inputs(cfg), outputs(cfg))
