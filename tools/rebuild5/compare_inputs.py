# SPDX-License-Identifier: GPL-3.0-or-later
"""Proof for the stages s20 to s38: is what they made the same, byte for byte, as an earlier result on this PC? Both sides are only read.

python compare_inputs.py --config rebuild5.toml --reference FOLDER [--part unpack c objects sharing]
    FOLDER is an earlier work folder with game/OpenSmash, objects, objects-nonan and sharing in it.
    Exit code 0: all the same. 3: something differs; the first names are shown. unpack reads 37 GB, the others about 25 GB together.

python compare_inputs.py --reference FOLDER --record
    writes expected-inputs.json: the sizes and checksums of the program, the fighter modules and their images. Checksums only, no game data.
"""
import argparse
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import common
import inputs_common as ic

PARTS = ('unpack', 'c', 'objects', 'sharing')


def record(top):
    dump, build = top / 'game/OpenSmash/dump', top / 'game/OpenSmash/build'
    files = [*(dump / 'exefs' / n for n in ('main', 'main.npdm', 'rtld', 'sdk', 'subsdk0')), dump / 'nro/bases.txt', *sorted((dump / 'nro').glob('*.nro')),
             *sorted((dump / 'modules').glob('*.reloc.bin'))]
    layers = [dump / 'modules' / Path(l).name for l in (dump / 'modules/romfs.cfg').read_text(encoding='utf-8').splitlines()[1:]]
    # an .nca is named after its content; game_source.txt has the name of the update's
    source = (dump / 'game_source.txt').read_text(encoding='utf-8')
    ids = [w[:32] for w in source.split() if w.endswith('.nca') and len(w) == 36]
    folders = [build / n for n in ic.BOOT] + sorted(p for p in (build / 'nro').iterdir() if (p / 'manifest.tsv').is_file())
    with ThreadPoolExecutor(4) as pool:
        sums = dict(zip((f.relative_to(dump).as_posix() for f in files), pool.map(common.sha256, files)))
    common.write_json(HERE / 'expected-inputs.json', dict(
        what='Of game version 13.0.5: sizes and SHA-256 of files that the stages make from the game. Written by compare_inputs.py --record',
        programs={**ic.expected().get('programs', {}), **({'update': ids[0]} if len(ids) == 1 else {})}, c_files=sum(len(ic.manifest(f)) for f in folders),
        sizes={f.relative_to(dump).as_posix(): f.stat().st_size for f in [*files, *layers]}, sha256=sums))
    print(f'{len(sums)} files recorded')


def pairs(cfg, top, part):
    """[(name, new file, reference)] of both sides together."""
    def both(name, new, old, patterns):
        names = {p.relative_to(root).as_posix() for root in (new, old) if root.is_dir() for pattern in patterns for p in root.rglob(pattern) if p.is_file()}
        return [(f'{name}/{n}', new / n, old / n) for n in sorted(names)]
    tree = top / 'game/OpenSmash'
    if part == 'unpack':                # romfs.cfg names folders of the PC, so it is left out; its layers are compared
        return [*both('exefs', ic.dump(cfg) / 'exefs', tree / 'dump/exefs', ['*']), *both('fonts', ic.dump(cfg) / 'fonts', tree / 'dump/fonts', ['*.bfttf']),
                *both('nro', ic.dump(cfg) / 'nro', tree / 'dump/nro', ['*.nro', 'bases.txt']),
                *both('modules', ic.dump(cfg) / 'modules', tree / 'dump/modules', ['*.nca', 'romfs.layers', 'romfs_patch.bin', 'aoc.cfg', '*.reloc.bin'])]
    if part == 'c':
        return [r for n in [*ic.BOOT, 'nro'] for r in both(n, ic.build(cfg) / n, tree / 'build' / n, ['*.c', 'manifest.tsv'])]
    if part == 'objects':
        return [*both('main', cfg.main_objects / 'main', top / 'objects-nonan/main', ['*.o']),
                *[r for n in ('sdk', 'subsdk0', 'nro-pic') for r in both(n, cfg.objects / n, top / 'objects' / n, ['*.o'])]]
    return [r for i in range(1, 20) for r in both(f'batch{i:02}', cfg.sharing / f'batch{i:02}', top / f'sharing/batch{i:02}', ['*.o', '*.h', 's*.c', 'g*.c'])]


def same(row):
    name, new, old = row
    if not new.is_file() or not old.is_file():
        return name, 'only in the reference' if old.is_file() else 'not in the reference'
    if new.samefile(old):
        return name, None
    if new.stat().st_size != old.stat().st_size:
        return name, f'{new.stat().st_size:,} bytes, not {old.stat().st_size:,}'
    with open(new, 'rb') as a, open(old, 'rb') as b:
        while True:
            x, y = a.read(1 << 22), b.read(1 << 22)
            if x != y:
                return name, 'other content'
            if not x:
                return name, None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--config', type=Path, default=HERE / 'rebuild5.toml')
    parser.add_argument('--reference', type=Path, required=True)
    parser.add_argument('--part', nargs='+', choices=PARTS, default=PARTS)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    if args.record:
        record(args.reference)
        return 0
    cfg, bad = common.Config(args.config), 0
    for part in args.part:
        rows = pairs(cfg, args.reference, part)
        with ThreadPoolExecutor(4) as pool:
            different = [(n, why) for n, why in pool.map(same, rows) if why]
        print(f'{part}: {len(rows) - len(different)} of {len(rows)} files are the same', flush=True)
        for name, why in different[:20]:
            print(f'   {name}: {why}', flush=True)
        bad += len(different) or not rows
    return 3 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
