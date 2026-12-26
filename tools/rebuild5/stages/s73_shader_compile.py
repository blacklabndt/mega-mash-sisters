# SPDX-License-Identifier: GPL-3.0-or-later
"""Compiles every shader, one file each, with as many processes at once as `jobs` says. The longest shader stage.

It can be stopped at any time: finished files are not made again. They are in work/shaders/cache-<hash>, a folder for each state
of the translator's source. Result: outcomes.txt, one line for each shader: tool, kind, name, outputs, outcome, milliseconds.

If your console once wrote logs with lines "... not in the shader cache", put them (*.log) into work/shaders/console-logs before
this stage: the shaders they name are then made for the outputs they were drawn with too. This is optional.
"""
import subprocess
import threading
import time
from collections import Counter
from concurrent.futures import ThreadPoolExecutor

import shader_common as S
from common import Problem

NAME = 'Compile the shaders'
DISK = 3_000_000_000        # 1.9 GB of files, and what 68,000 small files lose to the disk's block size
EVERY = 30                  # seconds between two lines about the progress


def inputs(cfg):
    p = S.Places(cfg)
    return [p.keys, p.programs, *p.deciding(), *sorted(p.logs.glob('*.log'))]


def outputs(cfg):
    return [S.Places(cfg).outcomes]


def batches(keys, jobs):
    """Every job gets every jobs-th key: long and short ones are mixed."""
    keys = sorted(keys)
    return [part for part in (keys[i::jobs] for i in range(jobs)) if part]


def compile_with(p, tool, keys, jobs, cache, log):
    lists = p.shaders / 'lists'
    lists.mkdir(parents=True, exist_ok=True)
    parts = batches(keys, jobs)
    running, over, start = set(), threading.Event(), time.monotonic()

    def one(i):
        source, answer = lists / f'{tool}-{i}.txt', lists / f'{tool}-{i}.out'
        source.write_text(''.join(f'{k}\n' for k in parts[i]))
        with source.open() as inp, answer.open('w') as out, (lists / f'{tool}-{i}.log').open('w') as err:
            process = subprocess.Popen([str(p.tool(tool)), str(p.programs), str(cache), '--serve'], stdin=inp, stdout=out, stderr=err,
                                       creationflags=S.QUIET)
            running.add(process)
            try:
                code = process.wait()
            finally:
                running.discard(process)
        return code, [line[5:] for line in answer.read_text().splitlines() if line.startswith('done ')]

    def progress():
        while not over.wait(EVERY):
            done = sum(f.read_bytes().count(b'\n') for f in (lists / f'{tool}-{i}.out' for i in range(len(parts))) if f.is_file())
            seconds = time.monotonic() - start
            log(f'progress {done} of {len(keys)} ({100 * done // max(1, len(keys))} %), {seconds:.0f} s')

    for i in range(len(parts)):         # answers of an earlier run would be counted
        (lists / f'{tool}-{i}.out').unlink(missing_ok=True)
    watcher = threading.Thread(target=progress, daemon=True)
    watcher.start()
    try:
        with ThreadPoolExecutor(max(1, len(parts))) as pool:
            try:
                results = list(pool.map(one, range(len(parts))))
            except BaseException:       # stopped: do not leave the others running
                for process in list(running):
                    process.kill()
                raise
    finally:
        over.set()
        watcher.join()
    lines = [line for _, part in results for line in part]
    counts = Counter(line.split()[-2] for line in lines)
    log(f'{tool}: {len(lines)} of {len(keys)} answered in {time.monotonic() - start:.0f} s: ' + ', '.join(f'{n} {what}' for what, n in counts.most_common()))
    if any(code for code, _ in results) or len(lines) != len(keys):
        raise Problem(f'{tool}.exe did not finish its list; see work/shaders/lists. Run the stage again, it goes on where it stopped')
    return [f'{tool} {line}' for line in lines]


def run(cfg, log):
    p, jobs = S.Places(cfg), S.jobs(cfg)
    if cfg.dry_run:
        if p.keys.is_file():
            found = S.wanted(S.key_rows(p.keys.read_text()), S.logged_names(p.logs))
            log(f'would compile {sum(map(len, found.values()))} shaders, without those that are there already')
        else:
            log(f'would compile about {S.EXPECTED["shaders wanted"]} shaders')
        log(f'would run {jobs} processes of {p.tool("aot")} at once, then of {p.tool("aot-plain")}')
        return
    S.need([*inputs(cfg), p.tool('aot'), p.tool('aot-plain')])
    cache = p.cache()
    S.need_space(cache, DISK if not any(cache.glob('v1002_*')) else 500_000_000)
    names = S.logged_names(p.logs)
    if names:
        log(f'{len(names)} names from the logs in console-logs')
    lines = []
    for tool, keys in S.wanted(S.key_rows(p.keys.read_text()), names).items():
        log(f'{tool}: {len(keys)} shaders, {jobs} at once')
        if keys:
            lines += compile_with(p, tool, keys, jobs, cache, log)
    counts = Counter(line.split()[-2] for line in lines)
    bad = [line for line in lines if line.split()[-2] not in ('compiled', 'existing', 'tables')]
    for line in bad[:20]:
        log('not made: ' + line)
    if len(bad) > len(lines) / 100:
        raise Problem(f'{len(bad)} of {len(lines)} shaders could not be made')
    if bad:
        log(f'note: {len(bad)} shaders were not made; the console makes them when it first needs them')
    partial = p.outcomes.with_suffix('.partial')
    partial.write_text(''.join(f'{line}\n' for line in lines))
    partial.replace(p.outcomes)
    S.write_record(p.record('s73'), inputs(cfg), wanted=len(lines), outcomes=counts, cache=cache.name, sizes=S.sizes(p.outcomes))


def check(cfg):
    p = S.Places(cfg)
    problems = S.record_problems(p.record('s73'), inputs(cfg), outputs(cfg))
    if not problems and not (p.shaders / S.read_record(p.record('s73'))['cache']).is_dir():
        problems = ['the folder of the finished shaders is missing']
    return problems
