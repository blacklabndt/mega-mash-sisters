# SPDX-License-Identifier: GPL-3.0-or-later
"""find_programs.py <tools folder of the port's source> <dump/modules> <output>: the work of stage s71, in a Python with Cryptodome."""
import sys
import time
from pathlib import Path

sys.dont_write_bytecode = True
tools, modules, target = map(Path, sys.argv[1:4])
sys.path.insert(0, str(tools))
import shader_aot  # noqa: E402

began, errors, last = time.time(), [], [None]


def progress(what, done, total):
    percent = 100 * done // total if total else 100
    if percent // 10 != last[0]:
        last[0] = percent // 10
        print(f'progress {what} {done} of {total} ({percent} %)', flush=True)


found, unread = shader_aot.find_programs(shader_aot.A.Arc(str(modules / 'romfs.cfg')), errors, progress=progress,
                                         modules=[str(modules / f'{m}.reloc.bin') for m in shader_aot.MODULES])
if unread:
    raise SystemExit(f'{unread} game files could not be read: {errors[:1]}')
shader_aot.write_pack(found, str(target))
print(f'{len(found)} programs in {time.time() - began:.0f} s', flush=True)
