# SPDX-License-Identifier: GPL-3.0-or-later
"""The work of stage s76, in a Python with Cryptodome: which shaders of the pack belong to which file of data.arc.

scene_index.py <tools folder of the port's source> <dump/modules> <programs.pack> <keys.txt> <shader pack> <extra.txt> <output> <facts.json>

What a file brings:
  eff, small nushdb, arc   its vertex programs, and each pixel program with the vertex programs beside it
  numatb (materials)       the programs its labels name in the large nushdbs, a pixel program with its label's vertex program
What the first start prepares: the programs in PREPARE_FILES files or more and those of the effects that every scene shares, the
most shared first, after the pack's few that no file tells of (extra.txt) and the executables'.
Form, little-endian: "SSBUSCEN", u32 2, u32 files, u32 refs, u32 programs, u32 start, u32 prepare;
  files, sorted by offset: u64 offset in data.arc, u32 stored bytes, u32 first ref, u32 refs, u32 kind (0 materials, 1 what other
  files have too, 2 the rest; a file may have a row of each)
  refs: u32 program;  programs: u64 hash, u64 tables, u32 vs_outputs, u32 stage (0 vertex, 1 pixel), u32 DXBC bytes, u32 0
  start: the first `start` refs are the programs in the game's executables; prepare: the last `prepare` refs, in the order to make them.
"""
import bisect
import collections
import hashlib
import json
import re
import struct
import sys
import time
from pathlib import Path

sys.dont_write_bytecode = True
LABEL = re.compile(rb'(SFX_\w+?_[0-9a-fA-F]{16})')
LARGE_DATABASE = 500        # programs: these are read whole at every start, the materials say what is needed of them
PREPARE_FILES = 3           # what real play uses goes by the number of files a shader is in: in one 5-30 %, in three 50-70 %, in six 90 %
KINDS = {0: 'materials', 1: 'others'}


def read_programs(pack, keys):
    """digest of the bytes -> (stage, name, output mask) for the programs whose shaders do not depend on a draw's tables."""
    rows = [line.split() for line in Path(keys).read_text().splitlines()]
    raw = Path(pack).read_bytes()
    count, at, known = struct.unpack_from('<I', raw, 4)[0], 8, {}
    if count != len(rows):
        raise SystemExit('the list of names is not that of the programs')
    for i in range(count):
        stage, size, pairs = struct.unpack_from('<3I', raw, at)
        begin = at + 12 + 4 * pairs
        index, kind, _, _, state, _, name, mask, tables, *_ = rows[i]
        if int(index) != i or kind != ('vs', 'ps')[stage]:
            raise SystemExit(f'line {i + 1} of the list of names is not that of program {i}')
        if state == 'ok' and tables == '0':
            known[hashlib.blake2b(raw[begin:begin + size], digest_size=16).digest()] = (stage, int(name, 16), int(mask, 16))
        at = begin + size
    return known


def read_pack(path):
    """hash of the file name -> bytes of the shader"""
    with open(path, 'rb') as f:
        magic, version, count = struct.unpack('<8sII', f.read(16))
        if (magic, version) != (b'SSBUDXBC', 1):
            raise SystemExit('this is not a shader pack')
        return {name: size for name, _, size, _ in struct.iter_unpack('<QQII', f.read(24 * count))}


def name_hash(name):
    h = 1469598103934665603
    for b in name.encode('ascii'):
        h = ((h ^ b) * 1099511628211) & 0xffffffffffffffff
    return h


class Programs:
    """The table of programs, in the order of their first use."""

    def __init__(self, pack):
        self.pack, self.rows, self.index = pack, [], {}

    def ref(self, stage, name, outputs):
        """[place in the table], or nothing when the pack has no such shader."""
        key = (name, 0, outputs if stage else 0, stage)
        if key not in self.index:
            size = self.pack.get(name_hash(f'v1002_{"vp"[stage]}s_{name:016x}_{key[2]:08x}_{0:016x}.dxbc'))
            if size is None:
                return []
            self.index[key] = len(self.rows)
            self.rows.append((*key, size))
        return [self.index[key]]

    def named(self, file):
        """A shader of the pack by its file name, for those that no game file tells of. Compute shaders are not made ahead."""
        m = re.fullmatch(r'v1002_([vp])s_([0-9a-f]{16})_([0-9a-f]{8})_([0-9a-f]{16})\.dxbc', file)
        size = self.pack.get(name_hash(file)) if m else None
        if not size:
            return []
        key = (int(m[2], 16), int(m[4], 16), int(m[3], 16), 'vp'.index(m[1]))
        if key not in self.index:
            self.index[key] = len(self.rows)
            self.rows.append((*key, size))
        return [self.index[key]]

    def beside(self, found):
        """A file's programs in its order: every vertex program, each pixel program with its neighbours' outputs."""
        refs = []
        for j, (_, (stage, name, mask)) in enumerate(found):
            if stage == 0:
                refs += self.ref(0, name, 0)
                continue
            before = next((p[2] for _, p in reversed(found[:j]) if p[0] == 0), None)
            after = next((p[2] for _, p in found[j + 1:] if p[0] == 0), None)
            for outputs in dict.fromkeys((before, after)):
                if outputs is not None:
                    refs += self.ref(1, name, outputs)
        return list(dict.fromkeys(refs))


def scan(S, data, step, start, known):
    """[(offset, program)] of one file, as shader_aot.add_file cuts it."""
    mv = memoryview(data)
    at = [k for k in (m.start() for m in S.HEADER_START.finditer(data))
          if k >= start and (k - start) % step == 0 and k < len(data) - 0x60 and S.is_header(int.from_bytes(mv[k:k + 4], 'little'))]
    found = []
    for j, k in enumerate(at):
        end = min(len(data), k + S.MAX_PROGRAM, at[j + 1] if j + 1 < len(at) else len(data))
        program = known.get(hashlib.blake2b(mv[k:end], digest_size=16).digest())
        if program:
            found.append((k, program))
    return found


def database(data):
    """[(begin, end, name)] of a shader database's binaries."""
    if data[:4] != b'HBSS' or data[16:20] != b'RDHS':
        return []
    first, count = struct.unpack_from('<2Q', data, 24)
    first += 24
    rows = []
    for i in range(count):
        p = first + 56 * i
        name, _, _, binary, size = struct.unpack_from('<Q2I2Q', data, p)
        name += p
        rows.append((p + 16 + binary, p + 16 + binary + size, data[name:data.index(b'\0', name)].decode('ascii', 'replace')))
    return sorted(rows)


def form(files, start, extra, system, programs):
    """(the bytes of the output, number of shaders to prepare). files: [(offset, stored, kind, refs)]; system: offsets of the effects
    that every scene shares."""
    files = sorted(files)
    shared = collections.Counter(r for _, _, _, mine in files for r in set(mine))
    common = {r for offset, _, _, mine in files if offset in system for r in mine}
    first = sorted((r for r in shared if shared[r] >= PREPARE_FILES or r in common), key=lambda r: (-min(shared[r], 6), -shared[r], r))
    prepare = list(dict.fromkeys([*extra, *start, *first]))
    refs, rows = list(start), []
    for offset, stored, kind, mine in files:
        parts = [(0, mine)] if kind == 0 else [(1, [r for r in mine if shared[r] > 1]), (2, [r for r in mine if shared[r] < 2])]
        for part, some in parts:
            if some:
                some = sorted(some, key=lambda r: -shared[r])
                rows.append(struct.pack('<Q4I', offset, stored, len(refs), len(some), part))
                refs += some
    refs += prepare
    return (struct.pack('<8s6I', b'SSBUSCEN', 2, len(rows), len(refs), len(programs), len(start), len(prepare)) + b''.join(rows)
            + struct.pack(f'<{len(refs)}I', *refs)
            + b''.join(struct.pack('<2Q4I', name, tables, mask, stage, size, 0) for name, tables, mask, stage, size in programs)), len(prepare)


def main(tools, modules, program_pack, keys, shader_pack, extra, target, facts):
    sys.path.insert(0, tools)
    import shader_aot as S
    began, modules = time.time(), Path(modules)
    known, programs = read_programs(program_pack, keys), Programs(read_pack(shader_pack))
    arc = S.A.Arc(str(modules / 'romfs.cfg'))
    start = []
    for name in S.MODULES:
        start += programs.beside(scan(S, (modules / f'{name}.reloc.bin').read_bytes(), 16, 0, known))
    start = list(dict.fromkeys(start))
    print(f'{len(start)} shaders for the start', flush=True)

    files, large = [], 0
    stages = collections.defaultdict(lambda: ([], []))      # label -> its vertex and pixel programs: they are in two databases
    for ext, (offset, stored, size, flags) in S.containers(arc):
        if not stored or not size:
            continue
        data = arc.read(offset, stored)
        if flags & 3:
            data = S.zstd_decompress(data)
        step, first = (8, 0) if ext == 'nushdb' else (256, 0x30)
        found = scan(S, data, step, first, known)
        if ext == 'nushdb' and len(found) >= LARGE_DATABASE:
            large += 1
            rows = database(data)
            begins = [r[0] for r in rows]
            for k, program in found:
                i = bisect.bisect_right(begins, k) - 1
                if i >= 0 and k < rows[i][1] and rows[i][2][-3:] in ('_VS', '_PS'):
                    stages[rows[i][2][:-3]][program[0]].append(program)
            continue
        refs = programs.beside(found)
        if refs:
            files.append((offset, stored, 1, refs))
    print(f'{len(files)} effect and shader files, {large} large databases, {time.time() - began:.0f} s', flush=True)

    labels = {}
    for label, (vertex, pixel) in stages.items():
        mine = [r for v in vertex for r in programs.ref(0, v[1], 0)] + [r for v in vertex for p in pixel for r in programs.ref(1, p[1], v[2])]
        labels[label] = list(dict.fromkeys(mine))

    # the material files
    want, seen, unknown = S.A.hash40('numatb'), set(), set()
    table, step, count = arc.tab['paths']
    system, effects = set(), S.A.hash40('eff')              # the effects that every scene shares
    folders = {S.A.hash40(f + end) for f in ('effect/system/common', 'effect/system/item') for end in ('', '/')}
    for i in range(count):
        path, ext, parent = struct.unpack_from('<3Q', arc.t, table + i * step)
        shared_effects = ext & S.LOW40 == effects and parent & S.LOW40 in folders
        if ext & S.LOW40 != want and not shared_effects:
            continue
        info = arc._entry('info_indices', path >> 40, '<2I')[1]
        to_data, flags = arc._entry('infos', info, '<4I')[2:]
        where = arc._data(to_data + 1 if flags & 0x8000 else to_data)
        if shared_effects and where:
            system.add(where[0])
            continue
        if not where or not where[1] or not where[2] or where[0] in seen:
            continue
        seen.add(where[0])
        data = arc.read(where[0], where[1])
        if where[3] & 3:
            data = S.zstd_decompress(data)
        refs = []
        for label in dict.fromkeys(m.decode() for m in LABEL.findall(data)):
            if label not in labels:
                unknown.add(label)
            refs += labels.get(label, [])
        refs = list(dict.fromkeys(refs))
        if refs:
            files.append((where[0], where[1], 0, refs))

    more = [r for name in Path(extra).read_text().split() for r in programs.named(name)]
    blob, prepare = form(files, start, more, system, programs.rows)
    Path(target).write_bytes(blob)
    kinds = collections.Counter(KINDS[k] for _, _, k, _ in files)
    record = dict(bytes=len(blob), sha256=hashlib.sha256(blob).hexdigest(), files=dict(kinds), programs=len(programs.rows), start=len(start), prepare=prepare,
                  system_files=len(system), large_databases=large, labels=len(labels), labels_unknown=len(unknown), seconds=round(time.time() - began))
    Path(facts).write_text(json.dumps(record, indent=1), encoding='utf-8')
    print(f'{len(files)} files name {len(programs.rows)} shaders, {time.time() - began:.0f} s', flush=True)


if __name__ == '__main__':
    main(*sys.argv[1:9])
