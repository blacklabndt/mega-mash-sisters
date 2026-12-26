# SPDX-License-Identifier: GPL-3.0-or-later
"""What the window can do and what it shows, without the window: runs rebuild5.py, follows it, keeps the state.

server.py gives this to the browser. Every public method may be called from any thread.
"""
import queue
import shutil
import sys
import threading
import time
from collections import deque
from datetime import datetime
from pathlib import Path

import parsers
from child import Child
from settings import SECTIONS, Settings, cleaned, found

HERE = Path(__file__).resolve().parent
LOG_LIMIT = 4000
PICKED_ONLY = ('port', 'tools')         # places with programs in them: they can only be chosen in a dialog on this computer


class Refused(Exception):
    """Something the person has to change first. The text is shown as it is."""


class Session:
    def __init__(self, tool_folder, data_folder):
        self.tool_folder = Path(tool_folder)
        self.settings = Settings(tool_folder, data_folder)
        self.lock, self.events = threading.RLock(), queue.Queue()
        self.children = {}                      # role: Child
        self.stages, self.titles = [], {}
        self.tracker, self.dry, self.started, self.outcome = None, False, None, None
        self.log, self.log_first, self.log_next = deque(maxlen=LOG_LIMIT), 0, 0
        self.check = {'lines': [], 'over': False, 'when': None}
        self.picked = set()
        self.whole, self.first, self.last = True, None, None
        self.problem = None
        self.window = {'own': False, 'close_asked': 0}      # set by app.py
        self.times = parsers.read_json(HERE / 'times.json') or {}
        self.build_folders = None               # work and output of the running build
        try:
            self.settings.fields()
        except (OSError, ValueError, KeyError) as error:
            self.problem = f'The settings of the tool could not be read. {type(error).__name__}: {error}'
        threading.Thread(target=self._listen, daemon=True).start()
        if not self.problem:
            with self.lock:                     # the listener must not see an event before the child is noted
                self._launch('list', ['list'])

    # ---- the tool -------------------------------------------------------------------------------------
    def _launch(self, role, arguments, details=None):
        """The program is always this Python with rebuild5.py; callers add only fixed options and checked values."""
        if self.problem:
            raise Refused(self.problem)
        python = Path(sys.executable).with_name('python.exe')
        name = f'build-{time.strftime("%Y%m%d-%H%M%S")}.txt' if role == 'build' else f'{role}.txt'
        try:
            command = [python, '-B', '-X', 'utf8', '-u', self.tool_folder / 'rebuild5.py', '--config', self.settings.config_for_run(), *arguments]
            child = Child(self.events)
            child.role, child.lines = role, []
            child.start(command, self.settings.data / 'output' / name, self.tool_folder, details)
        except (OSError, ValueError) as error:
            raise Refused(f'The tool could not be started. {error}') from error
        self.children[role] = child
        return child

    def _listen(self):
        while True:
            child, kind, value = self.events.get()
            with self.lock:
                if kind == 'exit':
                    if self.children.get(child.role) is child:
                        del self.children[child.role]
                    getattr(self, f'_{child.role}_over')(child, value)
                elif child.role == 'build':
                    self._add_log(value, self.tracker.feed(value))
                elif child.role == 'check':
                    self.check['lines'].append(value)
                else:
                    child.lines.append(value)

    def _add_log(self, text, stage=None):
        self.log.append((self.log_next, text.strip() if stage and text.startswith('   ') else text, stage))
        self.log_next += 1

    def _list_over(self, child, code):
        rows = parsers.parse_list(child.lines)
        if not rows:
            self.problem = 'The tool did not name its stages. It said: ' + ' '.join(child.lines[-3:])
            return
        self.stages, self.titles = [name for name, _ in rows], dict(rows)
        self.first, self.last = self.stages[0], self.stages[-1]
        self._find_earlier_run()

    # ---- setup ----------------------------------------------------------------------------------------
    def setup(self):
        with self.lock:
            if self.problem:
                return {'problem': self.problem, 'sections': [], 'changed': False, 'wrong': []}
            fields, sections = self.settings.fields(), []
            for section, title in SECTIONS.items():
                shown = [{'name': f['name'], 'label': f['label'], 'kind': f['kind'], 'value': f['value'], 'original': f['original'],
                          'choices': f['choices'], 'optional': f['optional'], 'found': found(f),
                          'typed': not (section in PICKED_ONLY and f['kind'] in ('file', 'folder'))} for f in fields if f['section'] == section]
                if shown:
                    sections.append({'title': title, 'fields': shown})
            return {'problem': None, 'sections': sections, 'changed': bool(self.settings.changes), 'wrong': self.settings.problems()}

    def save_setup(self, values):
        with self.lock:
            if 'build' in self.children:
                raise Refused('The settings cannot be changed while a build is running.')
            fields = {f['name']: f for f in self.settings.fields()}
            new = {name: f['value'] for name, f in fields.items()}
            for name, value in values.items():
                field = fields.get(name)
                if not field:
                    raise Refused('This setting is not known.')
                try:
                    value = cleaned(field, value)
                except ValueError as error:
                    raise Refused(str(error)) from None
                if (field['section'] in PICKED_ONLY and field['kind'] in ('file', 'folder') and value not in ('', field['value'], field['original'])
                        and (name, value) not in self.picked):
                    raise Refused(f'{field["label"]}: choose this one with Browse.')
                if value == '' and not field['optional'] and field['kind'] != 'text':
                    raise Refused(f'{field["label"]}: this one is needed.')
                new[name] = value
            before = self.settings.values()
            try:
                self.settings.save_changes(new)
            except (OSError, ValueError) as error:
                raise Refused(f'The settings could not be saved. {error}') from error
            if self.settings.values().get('work') != before.get('work'):
                self.tracker = self.outcome = None
                self.settings.remember(run=None)
            return self.setup()

    def field_for_dialog(self, name):
        """(title, wants a folder, where to start)"""
        with self.lock:
            field = next((f for f in self.settings.fields() if f['name'] == name and f['kind'] in ('file', 'folder')), None)
            if not field:
                raise Refused('This setting is not known.')
            return field['label'], field['kind'] == 'folder', str(field['value'])

    def chosen_in_dialog(self, name, path):
        """Returns the value for the setting and allows saving it."""
        with self.lock:
            self.picked.add((name, str(Path(path))))
            return str(Path(path))

    # ---- check ----------------------------------------------------------------------------------------
    def start_check(self):
        with self.lock:
            if 'check' in self.children:
                raise Refused('A check is running already.')
            self.check = {'lines': [], 'over': False, 'when': None}
            self._launch('check', ['check'])

    def stop_check(self):
        with self.lock:
            if 'check' in self.children:
                self.children['check'].stop()

    def _check_over(self, child, code):
        self.check['over'], self.check['when'] = True, time.time()

    def _check_view(self):
        view = parsers.parse_check(self.check['lines'], self.titles)
        view.update(running='check' in self.children, over=self.check['over'], when=self.check['when'])
        view['other'] = view['other'][-6:]
        return view

    # ---- choices for a build --------------------------------------------------------------------------
    def choose(self, **values):
        with self.lock:
            if 'build' in self.children:
                raise Refused('This cannot be changed while a build is running.')
            for name in ('first', 'last'):
                if name in values:
                    if values[name] not in self.stages:
                        raise Refused('This stage is not known.')
                    setattr(self, name, values[name])
            if 'whole' in values:
                self.whole = bool(values['whole'])

    def _chosen(self):
        if self.whole or not self.stages:
            return list(self.stages)
        return self.stages[self.stages.index(self.first):self.stages.index(self.last) + 1]

    def _usual(self, stage):
        minutes, gb = self.times.get(parsers.short(stage), (0, 0))
        return minutes, gb

    @staticmethod
    def _free(folder):
        for place in (Path(folder or '?'), *Path(folder or '?').parents):
            if place.is_absolute() and not str(place).startswith(('\\\\', '//')) and place.is_dir():
                return shutil.disk_usage(place).free / 2**30      # as Explorer shows it
        return None

    def _plan(self):
        values, chosen = self.settings.values(), self._chosen()
        if not values.get('package'):               # that stage does nothing then
            chosen = [s for s in chosen if parsers.short(s) != 's65'] or chosen
        problem = next(iter(self.settings.problems()), None)
        if not problem and not chosen:
            problem = 'The first stage must come before the last one.' if self.stages else 'The tool has not named its stages yet.'
        states = parsers.read_stage_states(values.get('work'), self.stages)
        left = [s for s in chosen if states[s]['state'] != 'finished']
        free, need = self._free(values.get('work')), 1.1 * sum(self._usual(s)[1] for s in left)
        return {'problem': problem, 'free': free, 'need': need, 'little_space': free is not None and free < need,
                'minutes': round(sum(self._usual(s)[0] for s in left)), 'stages': chosen}

    # ---- build ----------------------------------------------------------------------------------------
    def plan_build(self):
        """What to ask before a real build."""
        with self.lock:
            plan = self._plan()
            if plan['problem']:
                raise Refused(plan['problem'])
            warnings, work = [], self.settings.values()['work']
            if plan['little_space']:
                warnings.append(f'Only {plan["free"]:.0f} GB are free and this run can need {plan["need"]:.0f} GB. It would probably fail.')
            states = parsers.read_stage_states(work, self.stages)
            own = self.settings.memory.get('run') or {}
            ended = own.get('ended', 0) + 5 if own.get('work') == work else 0          # what our own build wrote before it ended is no sign
            log = Path(work) / 'logs' / 'rebuild5.log'
            if (any(s['state'] == 'interrupted' for s in states.values()) and log.is_file()
                    and log.stat().st_mtime > max(ended, time.time() - 900)):
                warnings.append('Something wrote to this work folder in the last 15 minutes and has not finished. Another build may be running '
                                'there. Two builds in one folder destroy each other\'s files.')
            return {**plan, 'warnings': warnings, 'work': work}

    def start_build(self, dry=False, accepted=()):
        """accepted: the warnings of plan_build that the person has seen."""
        with self.lock:
            if 'build' in self.children:
                raise Refused('A build is running already.')
            plan = self.plan_build()
            if not dry and any(w not in accepted for w in plan['warnings']):
                raise Refused(' '.join(plan['warnings']))
            chosen = self._chosen()
            arguments = ['run']
            if not self.whole:
                arguments += ['--from', parsers.short(self.first), '--to', parsers.short(self.last)]
            if dry:
                arguments.append('--dry-run')
            before = self.tracker, self.dry, self.outcome
            self.tracker, self.dry, self.outcome = parsers.RunTracker(self.stages, chosen), bool(dry), None
            self.log.clear()
            self.log_first = self.log_next
            try:
                child = self._launch('build', arguments)
            except Refused:
                self.tracker, self.dry, self.outcome = before
                raise
            self.started = child.started
            if not dry:
                self.settings.remember(run={'child': child.record(), 'work': plan['work'], 'chosen': chosen})

    def stop_build(self):
        with self.lock:
            child = self.children.get('build')
            if child:
                child.stop()

    def _build_over(self, child, code):
        tracker, saved = self.tracker, self.settings.memory.get('run')
        stopped = child.stopped or bool(saved and saved.get('stopped') and not self.dry)
        if code is None and saved:
            code = saved.get('code')
        code = tracker.finish(code, stopped)
        failed = next((s for s in self.stages if tracker.state[s] == 'failed'), None)
        if stopped:
            kind, text = 'stopped', 'Stopped. Start again to go on.'
        elif code:
            kind = 'failed'
            what = f'"{self.titles[failed]}"' if failed else 'The dry run' if self.dry else 'The build'
            text = f'{what} failed: {tracker.error or "see the log"}'
        elif self.dry:
            wanted = [s for s in self.stages if tracker.state[s] == 'would run']
            kind, text = 'dry', 'Dry run finished. ' + (f'{len(wanted)} stages would run, {len(tracker.stages) - len(wanted)} would not.' if wanted else 'Everything is up to date.')
        else:
            kind, text = 'done', 'Finished.'
        self.outcome = {'kind': kind, 'text': text}
        if not self.dry and saved:
            self.settings.remember(run={'ended': time.time(), **saved, 'code': code, 'stopped': stopped})

    def _find_earlier_run(self):
        """A build that was left running, or the last one, when this program ended."""
        saved = self.settings.memory.get('run')
        if not saved:
            return
        try:
            self.tracker, self.dry = parsers.RunTracker(self.stages, saved['chosen']), False
            self.started = saved['child']['started']
            self.children['build'] = Child.attach(saved['child'], self.events, 'build')
        except (KeyError, TypeError, OSError):
            self.tracker = None
            self.settings.remember(run=None)

    def _stage_view(self):
        """While something runs, or after it: its progress. Otherwise: what the work folder has."""
        stored, view = parsers.read_stage_states(self.settings.values().get('work'), self.stages), []
        for stage in self.stages:
            old = stored[stage]
            state, seconds = old['state'], old['seconds']
            if self.tracker:
                state = self.tracker.state.get(stage, 'not in this run')
                if state == 'running':
                    try:
                        seconds = max(0, time.time() - datetime.strptime(old['started'], '%Y-%m-%d %H:%M:%S').timestamp())
                    except (KeyError, TypeError, ValueError):
                        seconds = 0
                elif state == 'done':
                    seconds = self.tracker.seconds.get(stage, seconds)
                elif state not in ('skipped', 'not in this run'):
                    seconds = None
            minutes = self._usual(stage)[0]
            view.append({'name': stage, 'title': self.titles[stage], 'state': state, 'seconds': seconds, 'minutes': minutes,
                         'percent': self.tracker.percent.get(stage) if self.tracker else None,
                         'reason': self.tracker.reason.get(stage) if self.tracker else None})
        return view

    def _progress(self, stages):
        """(share done in percent, seconds left), from the usual times and what a stage says of itself. None if there is nothing to estimate."""
        if not self.tracker or self.dry:
            return None, None
        usual = {s['name']: s['minutes'] * 60 for s in stages if s['state'] != 'not in this run'}
        total, done = sum(usual.values()), 0
        for stage in stages:
            if stage['state'] in ('done', 'skipped'):
                done += usual[stage['name']]
            elif stage['state'] == 'running':       # a stage that takes longer than usual counts as almost done
                share = stage['percent'] / 100 * usual[stage['name']] if stage['percent'] is not None else stage['seconds'] or 0
                done += min(share, 0.98 * usual[stage['name']])
        return (min(99, round(100 * done / total)), round(total - done)) if total else (None, None)

    # ---- result ---------------------------------------------------------------------------------------
    def _places(self):
        """{what: folder or file} of the results that are there."""
        values, places = self.settings.values(), {}
        if not values.get('output'):
            return places
        output = Path(values['output'])
        staged = parsers.read_json(output / 'staged.json') or {}
        title = staged.get('title_id')
        candidates = {'output': output, 'app': output / title if isinstance(title, str) and title else None, 'console-data': output / 'console-data',
                      'package': output / 'package', 'install': output / 'INSTALL.md'}
        for what, place in candidates.items():
            if place and place.exists():
                places[what] = place
        return places

    def _result(self):
        values = self.settings.values()
        places, staged = self._places(), {}
        if 'output' in places:
            staged = parsers.read_json(places['output'] / 'staged.json') or {}
        shaders = [{'name': f.name, 'bytes': f.stat().st_size} for f in sorted(places['console-data'].glob('shadercache-*')) if f.suffix in ('.pak', '.bin')] \
            if 'console-data' in places else []
        facts = {name: staged.get(name) for name in ('title_id', 'title_name', 'variant', 'eboot_sha256', 'bytes', 'files')} if 'app' in places else None
        return {'output': values.get('output', ''), 'app': facts, 'other_variant': bool(facts and facts['variant'] != values.get('variant')),
                'shaders': shaders, 'places': sorted(places)}

    def output(self, what='output'):
        with self.lock:
            place = self._places().get(what)
            if not place:
                raise Refused('That has not been made yet.')
            return place

    # ---- everything for the window --------------------------------------------------------------------
    def busy(self):
        with self.lock:
            return bool(self.children)

    def building(self):
        """A real build runs, one that closing the window must not end without a question."""
        with self.lock:
            return 'build' in self.children and not self.dry

    def remember(self, **values):
        with self.lock:
            self.settings.remember(**values)

    def view(self, log_from=0):
        with self.lock:
            if self.problem:
                return {'problem': self.problem}
            values = self.settings.values()
            build = self.children.get('build')
            start = max(log_from, self.log_first)
            lines = [entry for entry in self.log if entry[0] >= start][:2000]
            stages = self._stage_view()
            percent, left = self._progress(stages)
            variant = next(f for f in self.settings.fields() if f['name'] == 'variant')
            return {
                'problem': None, 'ready': bool(self.stages),
                'window': {**self.window, 'dark': self.settings.memory.get('dark')},
                'choice': {'work': values.get('work', ''), 'whole': self.whole, 'first': self.first, 'last': self.last, 'variant': variant['value'],
                           'variants': variant['choices'], 'package': bool(values.get('package'))},
                'plan': self._plan(), 'stages': stages, 'check': self._check_view(),
                'build': {'running': bool(build), 'dry': self.dry, 'current': self.tracker.current() if self.tracker else None,
                          'seconds': time.time() - self.started if build else None, 'outcome': self.outcome,
                          'percent': percent, 'left': left,
                          'chosen': [s for s in self.stages if self.tracker.state.get(s) != 'not in this run'] if self.tracker else []},
                'result': self._result(),
                'log': {'first': self.log_first, 'next': lines[-1][0] + 1 if lines else max(start, self.log_first), 'lines': lines}}

    def end(self, stop_build):
        """Before this program ends. Everything but a real build is stopped; the build only if asked."""
        with self.lock:
            for role, child in list(self.children.items()):
                if role != 'build' or self.dry or stop_build:
                    child.stop()
            saved = self.settings.memory.get('run')
            if stop_build and saved and 'build' in self.children and not self.dry:
                self.settings.remember(run={**saved, 'code': 1, 'stopped': True})
