# SPDX-License-Identifier: GPL-3.0-or-later
"""Puts the finished shaders into the one file that the port opens, reads it back and compares it.

Result: <output>/console-data/shadercache-pacing.pak, about 1.9 GB. It is made from your own game: never pass it on.
Form, little-endian: "SSBUDXBC", u32 1, u32 count; count times u64 FNV-1a of the file name, u64 offset, u32 size, u32 0, sorted by
the first; then the shaders.

A few hundred shaders cannot be made ahead of time, because they depend on values of the running game. The console makes them and
keeps them in the folder dump/shadercache of the title's data. If you copy its files (v1002_*.dxbc) into work/shaders/console-cache
before this stage, they go into the pack too. This is optional.
"""
import hashlib
import importlib.util
import re

import shader_common as S
from common import Problem

NAME = 'Pack the shaders for the console'


def inputs(cfg):
    p = S.Places(cfg)
    return [p.outcomes, *own_files(p).values()]


def outputs(cfg):
    p = S.Places(cfg)
    return [p.pack, p.extra]


def own_files(p):
    """{name: file} of the shaders that the person's own console made."""
    form = re.compile(r'v1002_[a-z]s_[0-9a-f]{16}_[0-9a-f]{8}_[0-9a-f]{16}\.dxbc')
    return {f.name: f for f in sorted(p.own.glob('v1002_*.dxbc')) if form.fullmatch(f.name)}


def names_made(p):
    spec = importlib.util.spec_from_file_location('shader_coverage', S.HERE / 'stages/s74_shader_coverage.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.made_files(p.outcomes.read_text())


def write_pack(files, target, log):
    """Writes target from {name: file}. Returns (size, SHA-256)."""
    order = sorted((S.name_hash(n), n) for n in files)
    if len({h for h, _ in order}) != len(order):
        raise Problem('two shaders have the same hash of their name')
    target.parent.mkdir(parents=True, exist_ok=True)
    partial = target.with_suffix('.partial')
    offset, table, bad = S.HEADER.size + S.ENTRY.size * len(order), [], []
    with partial.open('wb') as f:
        f.write(S.HEADER.pack(b'SSBUDXBC', 1, len(order)) + bytes(S.ENTRY.size * len(order)))
        for i, (h, name) in enumerate(order, 1):
            data = files[name].read_bytes()
            if not S.whole(data):
                bad.append(name)
            f.write(data)
            table.append(S.ENTRY.pack(h, offset, len(data), 0))
            offset += len(data)
            if not i % 10000:
                log(f'progress {i} of {len(order)} ({100 * i // len(order)} %)')
        f.seek(S.HEADER.size)
        f.write(b''.join(table))
    if bad:
        for name in bad:
            files[name].unlink()
        partial.unlink()
        raise Problem(f'{len(bad)} files of finished shaders were damaged and have been deleted. Run stage s73 again (--force), it makes only these')
    log('reading it back')
    digest = hashlib.sha256()
    with partial.open('rb') as f:
        digest.update(f.read(S.HEADER.size + S.ENTRY.size * len(order)))
        for _, name in order:
            data = files[name].read_bytes()
            if f.read(len(data)) != data:
                raise Problem(f'the pack differs from {name}: the disk returns something else than was written')
            digest.update(data)
        if f.read(1):
            raise Problem('the pack has something after its end')
    problem = S.pack_problem(partial)
    if problem:
        raise Problem(problem)
    partial.replace(target)
    return offset, digest.hexdigest()


def run(cfg, log):
    p = S.Places(cfg)
    if cfg.dry_run:
        log(f'would write {p.pack}, about {S.EXPECTED["pack bytes"] / 1e9:.1f} GB')
        return
    S.need(inputs(cfg))
    S.need_space(p.console_data, 2_500_000_000)
    cache = p.shaders / S.read_record(p.record('s73'))['cache']
    files = {name: cache / name for name in names_made(p)}
    extra = {}
    for name, file in own_files(p).items():
        if name in files:
            continue
        if S.whole(file.read_bytes()):
            extra[name] = file
        else:
            log(f'left out: {name} from console-cache is not complete')
    if extra:
        log(f'{len(extra)} more shaders that your console made')
    size, digest = write_pack({**files, **extra}, p.pack, log)
    names = [*files, *extra]
    p.extra.write_text(''.join(f'{name}\n' for name in extra), encoding='ascii')
    log(f'{p.pack.name}: {len(names)} shaders, {size} bytes, SHA-256 {digest}')
    S.write_record(p.record('s75'), inputs(cfg), entries=len(names), sha256=digest, sizes=S.sizes(p.pack))


def check(cfg):
    p = S.Places(cfg)
    problems = S.record_problems(p.record('s75'), inputs(cfg), outputs(cfg))
    if not problems:
        problem = S.pack_problem(p.pack)
        problems = [problem] if problem else []
    return problems
