# SPDX-License-Identifier: GPL-3.0-or-later
"""Stands in for the real tool in the tests: prints the same kind of lines, sleeps, and builds nothing.

FAKE_SECONDS is the time of a stage, FAKE_FAIL the name of a stage that fails.
"""
import argparse
import json
import os
import subprocess
import sys
import time
import tomllib
from pathlib import Path

STAGES = {'s10_inputs': 'Look at the files', 's50_runtime': 'Compile the runtime', 's60_app': 'Make the folder', 's65_package': 'Make a package'}
ORDER = list(STAGES)
parser = argparse.ArgumentParser()
parser.add_argument('--config', type=Path)
parser.add_argument('command', choices=('list', 'check', 'run'))
parser.add_argument('--from', dest='first', default=ORDER[0])
parser.add_argument('--to', dest='last', default=ORDER[-1])
parser.add_argument('--dry-run', action='store_true')
args = parser.parse_args()
if args.command == 'list':
    print(''.join(f'{name:22} {title}\n' for name, title in STAGES.items()), end='')
    sys.exit()
if args.command == 'check':
    print('-- s10_inputs\nok    one\nwarn  two\n-- s60_app\nFAIL  three\n\n1 failures, 1 warnings, 1 ok')
    sys.exit(1)
config = {k: v for t in tomllib.loads(args.config.read_text(encoding='utf-8')).values() for k, v in t.items()}
work, output = Path(config['work']), Path(config['output'])
places = [next(i for i, s in enumerate(ORDER) if s.startswith(name)) for name in (args.first, args.last)]


def state(stage, **what):
    file = work / 'state' / f'{stage}.json'
    file.parent.mkdir(parents=True, exist_ok=True)
    file.write_text(json.dumps(what))


for stage in ORDER[places[0]:places[1] + 1]:
    file = work / 'state' / f'{stage}.json'
    if file.is_file() and 'finished' in file.read_text():
        print(f'== {stage}: up to date', flush=True)
        continue
    print(f'== {stage}: {"would run" if args.dry_run else "running"}\n   why: not run yet', flush=True)
    if args.dry_run:
        continue
    now = time.strftime('%Y-%m-%d %H:%M:%S')
    state(stage, started=now)
    (work / 'logs').mkdir(exist_ok=True)
    code = f"import os, time; print('worker', os.getpid(), flush=True); time.sleep({float(os.environ.get('FAKE_SECONDS', 0.3))})"
    with open(work / 'logs/worker.txt', 'ab') as log:
        child = subprocess.Popen([sys.executable, '-c', code], stdout=log)
        print(f'   worker {child.pid}\n   progress 1 of 4 (25 %)', flush=True)
        child.wait()
    if os.environ.get('FAKE_FAIL') == stage:
        print(f'== {stage}: failed: the disk is full', flush=True)
        sys.exit(1)
    if stage == 's60_app':
        (output / 'PPSA00000').mkdir(parents=True, exist_ok=True)
        (output / 'staged.json').write_text(json.dumps({'title_id': 'PPSA00000', 'variant': config['variant'], 'files': 3, 'bytes': 5000000}))
        (output / 'INSTALL.md').write_text('how to')
    state(stage, started=now, finished=now, seconds=1)
    print(f'== {stage}: done, 1 s', flush=True)
