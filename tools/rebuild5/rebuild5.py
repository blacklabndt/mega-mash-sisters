# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the PS5 title of game version 13.0.5 from your own game files and the port's source.

python rebuild5.py list                                    the stages, in order
python rebuild5.py check                                   is everything there and valid? changes nothing
python rebuild5.py run [--from s50] [--to s60] [--only s55] [--force] [--dry-run]
python rebuild5.py status                                  what has been made, and when

--config FILE names another file than rebuild5.toml beside this script. --dry-run only says what would be done.
A finished stage runs again only if a file it takes is newer than what it made, or one of its options changed.
Nothing is written outside the work and output folders of the toml. Nothing here contacts a console.
"""
import argparse
import importlib.util
import json
import sys
import time
import traceback
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import common
from common import Problem

# The order is that of the numbers, with two exceptions: the tools, the port's source and the libraries need no game, so they come first,
# and the package is made of the finished application folder, so it comes last.
FIRST, LAST = (40, 45, 46, 47), (65,)


class Stage:
    def __init__(self, file):
        self.name = file.stem
        self.number = int(file.stem[1:3])
        self.module, self.broken = None, None
        try:
            spec = importlib.util.spec_from_file_location('rebuild5_' + file.stem, file)
            module = importlib.util.module_from_spec(spec)
            sys.modules[spec.name] = module
            spec.loader.exec_module(module)
            missing = [n for n in ('NAME', 'inputs', 'outputs', 'run', 'check') if not hasattr(module, n)]
            if missing:
                self.broken = 'it has no ' + ', '.join(missing)
            else:
                self.module = module
        except Exception as error:
            self.broken = f'{type(error).__name__}: {error}'

    @property
    def title(self):
        return self.module.NAME if self.module else f'cannot be loaded: {self.broken}'

    @property
    def place(self):
        return (0 if self.number in FIRST else 2 if self.number in LAST else 1, self.number, self.name)


def stages():
    return sorted((Stage(f) for f in (HERE / 'stages').glob('s[0-9][0-9]_*.py')), key=lambda s: s.place)


def find(found, text):
    number = common.stage_number(text)
    for index, stage in enumerate(found):
        if stage.number == number and (len(text) < 4 or stage.name == text.lower()):
            return index
    raise Problem(f'there is no stage {text}')


def one_line(error):
    return ' '.join(str(error).split()) or type(error).__name__


def say(line):
    print(line, flush=True)


def values(cfg):
    """Stops if the toml itself is wrong."""
    problems = cfg.problems()
    for problem in problems:
        say('FAIL  ' + problem)
    if problems:
        raise Problem(f'{cfg.file.name} has to be corrected first')


# ---- the commands -----------------------------------------------------------------------------------
def do_list(found):
    for stage in found:
        say(f'{stage.name:22} {stage.title}')
    return 1 if any(s.broken for s in found) else 0


def do_check(cfg, found):
    count = dict(ok=0, warn=0, FAIL=0)

    def show(kind, text):
        count[kind] += 1
        say(f'{kind:5} {text}')

    say('-- ' + cfg.file.name)
    problems = cfg.problems()
    for problem in problems:
        show('FAIL', problem)
    if not problems:
        show('ok', 'the values are possible')
        for stage in found:
            say('-- ' + stage.name)
            if stage.broken:
                show('FAIL', stage.title)
                continue
            try:
                said = stage.module.check(cfg)
            except Exception as error:
                said = [one_line(error)]
            for text in said:
                warning = text.startswith('warning: ')
                show('warn' if warning else 'FAIL', text.removeprefix('warning: '))
            if all(t.startswith('warning: ') for t in said):
                show('ok', 'outputs present')
    say(f'\n{count["FAIL"]} failures, {count["warn"]} warnings, {count["ok"]} ok')
    return 1 if count['FAIL'] else 0


def do_status(cfg, found):
    values(cfg)
    for stage in found:
        if stage.broken:
            say(f'{stage.name:22} {stage.title}')
            continue
        state = common.read_json(common.state_file(cfg, stage.name)) or {}
        try:
            why = common.why_run(cfg, stage.name, stage.module)
        except Exception as error:
            why = one_line(error)
        when = f'finished {state["finished"]}, {state["seconds"]} s' if state.get('finished') else f'started {state["started"]}' if state else 'never run here'
        say(f'{stage.name:22} {"up to date" if not why else "to do"}   {when}' + (f'   ({why})' if why else ''))
    return 0


def do_run(cfg, found, force):
    values(cfg)
    log = None
    if not cfg.dry_run:
        (cfg.work / 'logs').mkdir(parents=True, exist_ok=True)
        cfg.output.mkdir(parents=True, exist_ok=True)
        log = open(cfg.work / 'logs' / 'rebuild5.log', 'a', encoding='utf-8')
        log.write(f'\n=== {time.strftime("%Y-%m-%d %H:%M:%S")} {" ".join(sys.argv[1:])}\n')

    def tell(line):
        say(line)
        if log:
            log.write(line + '\n')
            log.flush()

    def told(line):             # the lines of a stage; "== " belongs to the driver
        for part in str(line).splitlines() or ['']:
            tell('   ' + part)

    def failed(name, error):
        text = one_line(error)
        tell(f'== {name}: failed: {text}')
        return 1

    try:
        for stage in found:
            if stage.broken:
                return failed(stage.name, stage.title)
            try:
                why = 'asked for' if force else common.why_run(cfg, stage.name, stage.module)
            except Exception as error:
                why = one_line(error)
            if not why:
                tell(f'== {stage.name}: up to date')
                continue
            tell(f'== {stage.name}: ' + ('would run' if cfg.dry_run else 'running'))
            told(f'why: {why}')
            state, start = common.state_file(cfg, stage.name), time.time()
            began = dict(started=time.strftime('%Y-%m-%d %H:%M:%S'), options=common.options_of(cfg, stage.module))
            if not cfg.dry_run:
                common.write_json(state, began)
            try:
                stage.module.run(cfg, told)
                if cfg.dry_run:
                    continue
                left = [p for p in stage.module.check(cfg) if not p.startswith('warning: ')]
                if left:
                    raise Problem('it ran, but ' + left[0])
            except Problem as error:
                return failed(stage.name, error)
            except KeyboardInterrupt:
                return failed(stage.name, 'stopped by the user')
            except (Exception, SystemExit) as error:
                if log:
                    traceback.print_exc(file=log)
                return failed(stage.name, f'{type(error).__name__}: {error}')
            seconds = round(time.time() - start)
            common.write_json(state, {**began, 'finished': time.strftime('%Y-%m-%d %H:%M:%S'), 'seconds': seconds})
            tell(f'== {stage.name}: done, {seconds} s')
        return 0
    finally:
        if log:
            log.close()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--config', type=Path, default=HERE / 'rebuild5.toml')
    commands = parser.add_subparsers(dest='command', required=True)
    for name in ('list', 'check', 'status', 'run'):
        sub = commands.add_parser(name)
        sub.add_argument('--config', type=Path, default=argparse.SUPPRESS)
        if name == 'run':
            sub.add_argument('--from', dest='first', metavar='sNN')
            sub.add_argument('--to', dest='last', metavar='sNN')
            sub.add_argument('--only', metavar='sNN')
            sub.add_argument('--force', action='store_true', help='also run stages that are up to date')
            sub.add_argument('--dry-run', action='store_true')
    args = parser.parse_args(argv)
    try:
        found = stages()
        if args.command == 'list':
            return do_list(found)
        cfg = common.Config(args.config)
        if args.command == 'check':
            return do_check(cfg, found)
        if args.command == 'status':
            return do_status(cfg, found)
        if args.only and (args.first or args.last):
            raise Problem('--only cannot be used together with --from or --to')
        if args.only:
            found = [found[find(found, args.only)]]
        else:
            first = find(found, args.first) if args.first else 0
            last = find(found, args.last) if args.last else len(found) - 1
            if first > last:
                raise Problem(f'{args.last} comes before {args.first}')
            found = found[first:last + 1]
        cfg.dry_run = bool(cfg.dry_run or args.dry_run)
        return do_run(cfg, found, args.force)
    except Problem as error:
        say('FAIL  ' + one_line(error))
        return 2


if __name__ == '__main__':
    raise SystemExit(main())
