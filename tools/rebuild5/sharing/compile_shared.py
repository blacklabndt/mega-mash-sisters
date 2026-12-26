# SPDX-License-Identifier: GPL-3.0-or-later
"""Compiles one batch that share.py wrote, and checks it against the objects it replaces. Writes checked.json when everything fits.

python compile_shared.py BATCH-FOLDER --clang CLANG --sdk INCLUDE-FOLDER --runtime RUNTIME-FOLDER --objects NRO-PIC-FOLDER [--workers 4]

The commands and levels are those of the 13.0.2 line's measure_objects.py. A finished object is kept: an interrupted run carries on.
"""
import argparse
import concurrent.futures
import ctypes
import json
import os
import struct
import subprocess
import sys
import time
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from share import elf_symbol_sizes

NEEDED = 2_000_000_000          # bytes of memory that must be free before another compiler starts


class _Status(ctypes.Structure):
    _fields_ = [('length', ctypes.c_uint32), ('load', ctypes.c_uint32)] + [(n, ctypes.c_uint64) for n in ('tp', 'phys', 'tc', 'commit', 'tv', 'av', 'ev')]


def free_memory():
    status = _Status()
    status.length = ctypes.sizeof(status)
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status))
    return status.phys


def allocated(path):
    """Bytes of the sections that are loaded."""
    data = path.read_bytes()
    start = struct.unpack_from('<Q', data, 40)[0]
    width, count = struct.unpack_from('<HH', data, 58)
    return sum(struct.unpack_from('<Q', data, at + 32)[0] for at in range(start, start + width * count, width) if struct.unpack_from('<Q', data, at + 8)[0] & 2)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folder', type=Path)
    for name in ('clang', 'sdk', 'runtime', 'objects'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--workers', type=int, default=4)
    args = parser.parse_args()
    folder, originals = args.folder.resolve(), args.objects.resolve()
    plan = json.loads((folder / 'sharing.json').read_text())
    flags = [args.clang, '-target', 'x86_64-sie-ps5', '-march=znver2', '-fPIE', '-fPIC', '-femulated-tls', '-funwind-tables', '-fno-strict-aliasing',
             '-ffp-contract=off', '-Wno-parentheses-equality', '-Wno-unreachable-code-generic-assoc', f'-ffile-prefix-map={folder}=shared',
             '-I', args.runtime, '-I', folder, '-isystem', args.sdk]
    jobs = dict(plan['unit_opt'])
    for module in plan['modules']:
        for line in (folder / module / 'manifest.tsv').read_text().splitlines():
            unit, _, largest = line.split('\t')
            if int(largest) > 50000 and f'{module}/{unit}' in jobs:
                jobs[f'{module}/{unit}'] = '-O0'
    jobs.update({'shared/' + s['unit']: s['opt'] for s in plan['shared_units']})
    env = {k: v for k, v in os.environ.items() if k.upper() not in ('CCC_OVERRIDE_OPTIONS', 'CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH')}

    def one(item):
        name, level = item
        source = folder / name
        shared, out = name.startswith('shared/'), source.with_suffix('.o')
        if shared and source.stat().st_size > 4_000_000:
            level = '-O0'
        if out.exists() and out.stat().st_mtime_ns > max(p.stat().st_mtime_ns for p in (source, folder / 'shared.h', args.runtime / 'recomp.h')):
            return
        while free_memory() < NEEDED:
            time.sleep(3)
        extra = ['-fvisibility=hidden']
        if shared or (originals / name).with_name(source.stem + '_cxx.cpp').exists():       # it has guest exception handlers, or may have
            wrapper = source.with_suffix('.cpp')
            wrapper.write_text(f'#include "recomp.h"\nextern "C" {{\n#include "{source.name}"\n}}\n')
            source = wrapper
            extra = ['-std=gnu++20', '-fexceptions', '-fcxx-exceptions', '-isystem', args.sdk / 'c++/v1']
        partial = out.with_suffix('.partial')
        done = subprocess.run([str(a) for a in [*flags, *extra, level, '-Werror=return-type', '-c', source, '-o', partial]], capture_output=True, env=env,
                              stdin=subprocess.DEVNULL, creationflags=subprocess.BELOW_NORMAL_PRIORITY_CLASS if os.name == 'nt' else 0)
        if done.returncode:
            errors = [l for l in done.stderr.decode(errors='replace').splitlines() if 'error:' in l]
            raise SystemExit(f'{name}: code {done.returncode}, {errors[0] if errors else "often too little memory"}')
        partial.replace(out)
        print(name, flush=True)

    with concurrent.futures.ThreadPoolExecutor(args.workers) as pool:
        list(pool.map(one, jobs.items()))

    old = new = 0
    found = set()
    for name in jobs:
        file = Path(name).with_suffix('.o')
        new += allocated(folder / file)
        if name in plan['unit_opt']:
            old += allocated(originals / file)
            now = elf_symbol_sizes(folder / file).keys()
            if elf_symbol_sizes(originals / file).keys() != now:
                raise SystemExit(f'{name}: other functions than in the object it replaces')
            found |= {f.decode() for f in now}
    names = {member['name'] for group in plan['groups'] for member in group['members']}
    if len(names) != sum(len(g['members']) for g in plan['groups']) or not names <= found:
        raise SystemExit('the shared functions are not the ones of the plan')
    print('Allocated section bytes', old, new, 'saved', old - new)
    result = folder / 'checked.json'
    result.with_suffix('.new').write_text(json.dumps(dict(original=old, shared=new, saved=old - new, symbols=len(found), wrappers=len(names))))
    os.replace(result.with_suffix('.new'), result)


if __name__ == '__main__':
    main()
