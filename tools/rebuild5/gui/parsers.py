# SPDX-License-Identifier: GPL-3.0-or-later
"""Turns what rebuild5.py prints, and the small files it leaves in the work folder, into plain data. No window code here."""
import json
import re
from pathlib import Path

STAGE = re.compile(r'^(s\d\d_\w+)\s+(\S.*)$')
EVENT = re.compile(r'^== (s\d\d_\w+): (running|up to date|would run|failed|done)(?:[:,] ?(.*))?$')


def parse_list(lines):
    """[(name, title)] of `rebuild5.py list`, in order."""
    return [(m[1], m[2].strip()) for m in map(STAGE.match, lines) if m]


def short(name):
    """s70_shader_tools -> s70: what --from and --to take, and what times.json is sorted by."""
    return name[:3]


# ---- check ----------------------------------------------------------------------------------------
def parse_check(lines, titles=None):
    """{'sections': [{'title', 'items': [{'level', 'text', 'more'}]}], 'summary', 'failures', 'warnings', 'ok'}"""
    result = {'sections': [], 'summary': None, 'failures': None, 'warnings': None, 'ok': None, 'other': []}
    item = None
    for line in lines:
        line = line.rstrip()
        summary = re.match(r'^(\d+) failures?, (\d+) warnings?, (\d+) ok$', line)
        found = re.match(r'^(ok|warn|FAIL)\s+(\S.*)$', line)
        if summary:
            result['summary'] = line
            result['failures'], result['warnings'], result['ok'] = map(int, summary.groups())
        elif line.startswith('-- '):
            result['sections'].append({'title': (titles or {}).get(line[3:], line[3:]), 'items': []})
            item = None
        elif found:
            if not result['sections']:
                result['sections'].append({'title': 'checks', 'items': []})
            item = {'level': found[1].lower(), 'text': found[2], 'more': []}
            result['sections'][-1]['items'].append(item)
        elif line.startswith('   ') and item:
            item['more'].append(line.strip())
        elif line:
            result['other'].append(line)
            item = None
    return result


def read_json(file):
    try:
        return json.loads(Path(file).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None


# ---- a dry run or a real run, line by line ------------------------------------------------------------
class RunTracker:
    """States: waiting, running, done, skipped, failed, stopped, would run, not in this run."""

    def __init__(self, stages, chosen=None):
        self.stages = list(stages)
        chosen = self.stages if chosen is None else chosen
        self.state = {s: 'waiting' if s in chosen else 'not in this run' for s in self.stages}
        self.seconds, self.reason, self.percent = {}, {}, {}
        self.now, self.error = None, None

    def current(self):
        return next((s for s in self.stages if self.state[s] == 'running'), None)

    def feed(self, line):
        """Returns the stage that the line belongs to, or None."""
        line = line.rstrip()
        event = EVENT.match(line)
        if event and event[1] in self.state:
            name, what, more = event.groups()
            self.state[name] = {'up to date': 'skipped'}.get(what, what)
            self.now = name
            if what == 'done':
                found = re.match(r'(\d+) s$', more or '')
                self.seconds[name] = int(found[1]) if found else None
                self.percent.pop(name, None)
            elif what == 'failed':
                self.error = more or 'See the log.'
            return name
        if line.startswith('   ') and self.now:
            text = line.strip()
            if text.startswith('why: '):
                self.reason[self.now] = text[5:]
            elif text.startswith('progress ') and (found := re.search(r'\((\d{1,3}) %\)', text)):
                self.percent[self.now] = min(100, int(found[1]))
            return self.now
        if re.match(r'^(FAIL  |rebuild5\.py: error: |\w*(Error|Exception|Exit)\b.*:)', line):
            self.error = line.removeprefix('FAIL  ')
        return None

    def finish(self, code, stopped=False):
        """The process has ended. Returns the exit code, or the likely one if it is not known."""
        if code is None:
            code = 1 if 'failed' in self.state.values() or self.error or {'waiting', 'running'} & set(self.state.values()) else 0
        now = self.current()
        if now:
            self.state[now] = 'stopped' if stopped else 'failed'
        return code


# ---- the work folder --------------------------------------------------------------------------------------
def read_stage_states(work, stages):
    """What the state files of the work folder say. Only reads. The tool writes work/state/<stage>.json."""
    found = {}
    for stage in stages:
        data = read_json(Path(work) / 'state' / f'{stage}.json') if work else None
        if not isinstance(data, dict) or not data:
            found[stage] = {'state': 'not run', 'seconds': None}
        elif data.get('finished'):
            found[stage] = {'state': 'finished', 'finished': data['finished'], 'seconds': data.get('seconds')}
        else:
            found[stage] = {'state': 'interrupted', 'started': data.get('started'), 'seconds': None}
    return found
