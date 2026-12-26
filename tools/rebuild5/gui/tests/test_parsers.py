# SPDX-License-Identifier: GPL-3.0-or-later
import json
import sys
import tempfile
import tomllib
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import parsers
import settings

FIXTURES, TOOL = HERE / 'fixtures', HERE.parent.parent
STAGES = ['s40_tools', 's10_inputs', 's73_shader_compile', 's65_package']


def lines(name):
    return (FIXTURES / name).read_text(encoding='utf-8').splitlines()


class Output(unittest.TestCase):
    def test_list(self):
        rows = parsers.parse_list(lines('list.txt'))
        self.assertEqual([name for name, _ in rows], STAGES)
        self.assertEqual(rows[2][1], 'Shaders: compile them')

    def test_check(self):
        result = parsers.parse_check(lines('check.txt'), dict(parsers.parse_list(lines('list.txt'))))
        self.assertEqual((result['failures'], result['warnings'], result['ok'], result['other']), (1, 1, 1, []))
        self.assertEqual([s['title'] for s in result['sections']], ['Check the tools', 'Look at your game files', 'Shaders: compile them'])
        self.assertEqual([s['items'][0]['level'] for s in result['sections']], ['ok', 'fail', 'warn'])

    def test_check_that_broke_off(self):
        result = parsers.parse_check(['Traceback (most recent call last):', "KeyError: 'work'"])
        self.assertIsNone(result['summary'])
        self.assertEqual(result['other'][-1], "KeyError: 'work'")

    def run_of(self, text, chosen=None):
        tracker = parsers.RunTracker(STAGES, chosen)
        for line in text:
            tracker.feed(line)
        return tracker

    def test_run(self):
        tracker = self.run_of(lines('run.txt'))
        self.assertEqual([tracker.state[s] for s in STAGES], ['skipped', 'done', 'running', 'waiting'])
        self.assertEqual((tracker.seconds['s10_inputs'], tracker.percent, tracker.current()), (75, {STAGES[2]: 50}, STAGES[2]))
        self.assertEqual(tracker.reason['s10_inputs'], 'an input is newer than the results')
        self.assertEqual((tracker.finish(None, stopped=True), tracker.state[STAGES[2]]), (1, 'stopped'))

    def test_dry_run(self):
        tracker = self.run_of(lines('dry-run.txt'), STAGES[:3])
        self.assertEqual([tracker.state[s] for s in STAGES], ['skipped', 'would run', 'would run', 'not in this run'])
        self.assertEqual((tracker.error, tracker.finish(0)), (None, 0))

    def test_failures(self):
        tracker = self.run_of(['== s10_inputs: running', '== s10_inputs: failed: work: the disk is full'])
        self.assertEqual((tracker.state['s10_inputs'], tracker.error, tracker.finish(1)), ('failed', 'work: the disk is full', 1))
        self.assertEqual(self.run_of(['FAIL  work is not set']).error, 'work is not set')
        self.assertIn('KeyError', self.run_of(['Traceback', "KeyError: 'x'"]).error)

    def test_stage_states(self):
        states = parsers.read_stage_states(FIXTURES, STAGES)
        self.assertEqual([states[s]['state'] for s in STAGES], ['finished', 'interrupted', 'not run', 'not run'])
        self.assertEqual(states['s40_tools']['seconds'], 60)


class ToolFiles(unittest.TestCase):
    """Against the driver and the example settings beside the window as they are now."""

    def test_times_of_every_stage(self):
        times = json.loads((HERE.parent / 'times.json').read_text(encoding='utf-8'))
        self.assertEqual({f.name[:3] for f in (TOOL / 'stages').glob('s[0-9][0-9]_*.py')} - set(times), set())

    def test_every_setting_has_words(self):
        for section, name, _ in settings.known_keys():
            if section not in settings.HIDDEN and name not in settings.HIDDEN:
                self.assertIn(name, settings.LABELS)

    def test_settings(self):
        with tempfile.TemporaryDirectory() as folder:
            mine = settings.Settings(TOOL, folder)
            before = mine.base_file().read_bytes()
            self.assertEqual(mine.config_for_run(), mine.base_file())
            values = {f['name']: f['value'] for f in mine.fields()}
            self.assertEqual(settings.SECTIONS.keys() - {f['section'] for f in mine.fields()}, {'other'})
            values.update(game_base='E:\\my-game\\Player\'s "games" #1', firmware='E:\\my-game\\\u00fc', variant='4k120', jobs=7, game_dlc='')
            mine.save_changes(values)
            file = mine.config_for_run()
            data, old = settings.flat(tomllib.loads(file.read_text(encoding='utf-8'))), mine.base_values()
            wanted = {**old, 'game_base': values['game_base'], 'firmware': values['firmware'], 'variant': '4k120', 'jobs': 7}
            wanted.pop('game_dlc', None)
            self.assertEqual(data, {n: v for n, v in wanted.items() if v != ''})
            self.assertEqual((file.parent, mine.base_file().read_bytes()), (Path(folder), before))

    def test_values(self):
        fields = {'jobs': {'name': 'jobs', 'label': 'Jobs', 'kind': 'number'}, 'work': {'name': 'work', 'label': 'Work', 'kind': 'folder', 'original': ''}}
        self.assertEqual(settings.cleaned(fields['jobs'], ' 12 '), 12)
        for name, value in (('jobs', 0), ('jobs', '65'), ('jobs', True), ('jobs', 'x'), ('work', 'relative'), ('work', 3)):
            with self.assertRaises(ValueError):
                settings.cleaned(fields[name], value)


if __name__ == '__main__':
    unittest.main()
