# SPDX-License-Identifier: GPL-3.0-or-later
"""Compares what was wanted with what was made, and with the shaders that logs of your own console asked for, if there are any.

Result: work/shaders/coverage.json. A shader that is missing is no fault of the build: the console makes it at its first use.
"""
import json
from collections import Counter

import shader_common as S
from common import Problem

NAME = 'Check that no shader is missing'
ALPHA = 0x616C706861743032


def inputs(cfg):
    p = S.Places(cfg)
    return [p.outcomes, p.keys, *sorted(p.logs.glob('*.log'))]


def report(cfg):
    return S.Places(cfg).shaders / 'coverage.json'


def outputs(cfg):
    return [report(cfg)]


def made_files(outcomes):
    """The file names of the shaders that were made, from the lines of outcomes.txt. Those with jump tables are left out:
    their code depends on values that are only known while the game runs."""
    names = []
    for line in outcomes.splitlines():
        _, kind, code, *mask, outcome, _ = line.split()
        if outcome in ('compiled', 'existing'):
            names.append(f'v1002_{kind}_{code}_{mask[0] if mask else "00000000"}_{0:016x}.dxbc')
    return names


def explain(rows, names, have):
    """How the logged names stand: in the pack, or why not."""
    known = {}
    for r in rows:
        if r[4] == 'ok':
            for text in (r[5], r[6]):
                code = int(text, 16)
                known.setdefault((r[1], code), 'known program')
                if r[1] == 'ps':
                    known.setdefault((r[1], ((code ^ ALPHA) * S.PRIME) & S.MASK64), 'variant for the alpha test')
    count = Counter()
    for name in names:
        kind, code, _, tables = S.split_name(name)
        if name in have:
            count['in the pack'] += 1
        elif int(tables, 16):
            count['with jump tables: made on the console'] += 1
        else:
            count[known.get((kind, code), 'program not found in the game files') + ', not in the pack'] += 1
    return dict(count)


def run(cfg, log):
    p = S.Places(cfg)
    if cfg.dry_run:
        log(f'would compare {p.outcomes.name} with the files of the finished shaders and with the logs in {p.logs.name}')
        return
    S.need(inputs(cfg))
    cache = p.shaders / S.read_record(p.record('s73'))['cache']
    made = made_files(p.outcomes.read_text())
    there = {f.name for f in cache.glob('v1002_*.dxbc')}
    lost = sorted(set(made) - there)
    log(f'{len(made)} shaders made, {len(lost)} of their files missing')
    if lost:
        raise Problem(f'{len(lost)} files of finished shaders are missing, first {lost[0]}. Run stage s73 again')
    names = S.logged_names(p.logs)
    logged = explain(S.key_rows(p.keys.read_text()), names, set(made))
    for what, n in logged.items():
        log(f'from the console logs: {n} {what}')
    if not names:
        log('no console logs to compare with (optional)')
    expected = S.EXPECTED['pack entries']
    if abs(len(made) - expected) > 100:
        log(f'note: 13.0.5 is expected to give about {expected} shaders')
    S.write_record(p.record('s74'), inputs(cfg))
    partial = report(cfg).with_suffix('.partial')
    partial.write_text(json.dumps({'made': len(made), 'logged': len(names), 'logged names': logged}, indent=1), encoding='utf-8')
    partial.replace(report(cfg))


def check(cfg):
    return S.record_problems(S.Places(cfg).record('s74'), inputs(cfg), outputs(cfg))
