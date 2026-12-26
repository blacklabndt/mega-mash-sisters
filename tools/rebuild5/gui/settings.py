# SPDX-License-Identifier: GPL-3.0-or-later
"""The settings of the tool as the window shows them, and what the window remembers for itself.

rebuild5.toml is only read. What the user changes is kept in data\\window.json. For a run, a complete toml with those changes is
written to data\\config-<hash>.toml and given to the tool with --config. Such a file is never written over, so a build that is
running keeps the settings it was started with. Which settings there are is said by common.py of the tool.
"""
import hashlib
import json
import os
import re
import sys
import time
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from common import KEYS, VARIANTS, Config, Problem  # noqa: E402

from parsers import read_json  # noqa: E402

SECTIONS = {'game': 'Your game files', 'folders': 'Where to work', 'port': "The port's source", 'tools': 'Programs', 'options': 'Options',
            'other': 'More settings of the file'}
HIDDEN = {'places', 'dry_run'}
LABELS = {
    'game_base': 'Base game file', 'game_update': 'Update 13.0.5 file', 'game_dlc': 'Folder with your DLC', 'keys': 'Folder with your keys',
    'firmware': 'Folder with your firmware', 'work': 'Work folder', 'output': 'Output folder', 'port_source': 'Folder with the source',
    'port_url': 'Address of the source', 'port_commit': 'Version of the source', 'python': 'Python', 'git': 'Git',
    'deps': 'PS5 toolchain', 'dxvk': 'DXVK source', 'vkd3d': 'vkd3d source', 'fsr_sdk': 'AMD FSR kit', 'base_tree': 'Helper sources',
    'pwsh': 'PowerShell 7', 'package_tool': 'Package maker', 'package_keys': 'Values for the package maker', 'vcvars': 'Visual Studio build tools',
    'clang_cl': 'Compiler for Windows', 'game_python': 'Python for the game files', 'variant': 'Picture', 'jobs': 'Programs at once', 'libraries': 'Libraries', 'title_id': 'Title id',
    'title_name': 'Name on the home screen', 'icon': 'Picture on the home screen', 'data_folder': 'Folder for saves on the console',
    'package': 'Make an install package', 'package_full': 'Game data in the package', 'package_keep_free': 'GB to keep free',
    'verify_inputs': 'Test the game files for damage'}
CHOICES = {'variant': dict(VARIANTS), 'libraries': {'ready': 'use the finished ones', 'build': 'compile them'}}
# Settings that may be left out: 'maybe' says when they are needed.
OPTIONAL = {'game_dlc', 'port_source', 'port_url', 'port_commit', 'python', 'git', 'dxvk', 'vkd3d', 'pwsh', 'package_tool', 'package_keys', 'vcvars', 'clang_cl', 'icon', 'game_python'}
FILES = {'game_base', 'game_update', 'python', 'git', 'pwsh', 'package_tool', 'package_keys', 'vcvars', 'clang_cl', 'icon', 'game_python'}
NUMBERS = {'jobs': (1, 64), 'package_keep_free': (0, 100_000)}
MORE = [('tools', 'game_python', 'path'), ('tools', 'vcvars', 'path'), ('tools', 'clang_cl', 'path'), ('options', 'verify_inputs', 'switch')]
# MORE: known to the stages, not to common.py


def known_keys():
    """[(section, name, kind)] in the order of the screen."""
    found = [(table, name, kind) for table, rows in KEYS.items() for name, kind, _ in rows]
    found += [row for row in MORE if row[1] not in {name for _, name, _ in found}]
    return found


def defaults():
    return {name: value for rows in KEYS.values() for name, _, value in rows}


def flat(data):
    """The tool does not care in which table a setting is."""
    found = {}
    for name, value in data.items():
        found.update(value if isinstance(value, dict) else {name: value})
    return found


def written(value):
    if isinstance(value, bool):
        return 'true' if value else 'false'
    if isinstance(value, (int, float)):
        return str(value)
    if isinstance(value, list):
        return '[' + ', '.join(map(written, value)) + ']'
    text = str(value)
    return f"'{text}'" if "'" not in text and text.isprintable() else json.dumps(text, ensure_ascii=False).replace('\x7f', '\\u007f')


def toml_text(values):
    """A toml with these settings, in the tables of the example."""
    tables = {}
    places = {name: table for table, name, _ in known_keys()}
    for name, value in values.items():
        tables.setdefault(places.get(name, 'other'), []).append(f'{name} = {written(value)}')
    text = ''.join(f'[{table}]\n' + '\n'.join(lines) + '\n\n' for table, lines in tables.items())
    if flat(tomllib.loads(text)) != values:
        raise ValueError('the settings cannot be written as a toml file')
    return text


class Settings:
    def __init__(self, tool_folder, data_folder):
        self.tool_folder, self.data = Path(tool_folder), Path(data_folder)
        self.memory_file = self.data / 'window.json'
        self.memory = read_json(self.memory_file) or {}

    # ---- the window's own memory
    def remember(self, **values):
        self.memory.update(values)
        self.data.mkdir(parents=True, exist_ok=True)
        new = self.memory_file.with_suffix('.new')
        for attempt in range(40):
            try:
                new.write_text(json.dumps(self.memory, indent=1), encoding='utf-8')
                new.replace(self.memory_file)
                return
            except PermissionError:         # a virus scanner or an earlier start of this program has the file open for a moment
                if attempt == 39:
                    raise
                time.sleep(0.05)

    @property
    def changes(self):
        return self.memory.get('changes', {})

    # ---- the tool's settings
    def base_file(self):
        own = self.tool_folder / 'rebuild5.toml'
        return own if own.is_file() else self.tool_folder / 'rebuild5.toml.example'

    def base_values(self):
        """What the toml says, with whole paths: the tool takes others from the folder of the file, and the copy is in another one."""
        file = self.base_file()
        values = flat(tomllib.loads(file.read_text(encoding='utf-8-sig')))
        paths = {name for _, name, kind in known_keys() if kind == 'path'}
        for name in paths & set(values):
            values[name] = self.whole(name, values[name])
        return values

    def whole(self, name, value):
        text = os.path.expandvars(os.path.expanduser(str(value)))
        if not text or Path(text).is_absolute() or name in ('git', 'pwsh') and Path(text).parent == Path('.'):
            return text
        return str((self.base_file().parent / text).resolve())

    def values(self):
        """The toml with the user's changes. An empty text takes a setting away."""
        values = {**self.base_values(), **self.changes}
        return {n: v for n, v in values.items() if v != ''}

    def fields(self):
        """What the setup screen shows, in the order of the sections above."""
        base, now, standard, found = self.base_values(), self.values(), defaults(), []
        known = known_keys()
        rows = [k for k in known if k[0] not in HIDDEN and k[1] not in HIDDEN]
        names = {name for _, name, _ in known}
        rows += [('other', n, 'switch' if isinstance(v, bool) else 'number' if isinstance(v, (int, float)) else 'text') for n, v in base.items()
                 if n not in names and isinstance(v, (str, bool, int, float))]
        for section, name, kind in rows:
            usual = standard.get(name)
            usual = '' if usual is None or name == 'python' else usual
            kind = 'choice' if name in CHOICES else ('file' if name in FILES else 'folder') if kind == 'path' else kind
            if name == 'verify_inputs':
                usual = True
            found.append({'name': name, 'section': section, 'label': LABELS.get(name, name), 'kind': kind, 'value': now.get(name, usual),
                          'original': base.get(name, usual), 'choices': CHOICES.get(name), 'optional': name in OPTIONAL or section == 'other'})
        return sorted(found, key=lambda f: list(SECTIONS).index(f['section']))

    def save_changes(self, values):
        """values: {name: value} of all fields. Only what differs from the toml is kept."""
        original = {f['name']: f['original'] for f in self.fields()}
        changes = {n: v for n, v in values.items() if v != original.get(n)}
        toml_text({n: v for n, v in changes.items() if v != ''} or {'jobs': 1})      # raises if it cannot be written
        self.remember(changes=changes)

    def config_for_run(self):
        """The file for --config: the tool's own toml, or a copy with the changes."""
        base = self.base_file()
        if not self.changes:
            return base
        text = toml_text(self.values())
        file = self.data / f'config-{hashlib.sha256(text.encode()).hexdigest()[:12]}.toml'
        if not file.is_file():
            self.data.mkdir(parents=True, exist_ok=True)
            file.write_text(text, encoding='utf-8')
        return file

    def problems(self):
        """What the tool itself says about the values, before it looks at any file."""
        try:
            return Config(self.config_for_run()).problems()
        except (Problem, ValueError, OSError) as error:
            return [str(error)]


def cleaned(field, value):
    """The value for the toml, or ValueError with the reason."""
    kind, label = field['kind'], field['label']
    if kind == 'switch':
        if not isinstance(value, bool):
            raise ValueError(f'{label}: on or off.')
        return value
    if kind == 'number':
        low, high = NUMBERS.get(field['name'], (0, 10 ** 9))
        if isinstance(value, str) and re.fullmatch(r'\d{1,9}', value.strip()):
            value = int(value)
        if isinstance(value, bool) or not isinstance(value, int) or not low <= value <= high:
            raise ValueError(f'{label}: a whole number from {low} to {high}.')
        return value
    if not isinstance(value, str) or len(value) > 1000 or any(ord(c) < 32 for c in value):
        raise ValueError('This setting is not known or its text cannot be used.')
    value = value.strip()
    if kind == 'choice':
        if value not in field['choices']:
            raise ValueError(f'{label}: this choice is not known.')
        return value
    if kind in ('file', 'folder') and value:
        if not (Path(value).is_absolute() or field['name'] in ('git', 'pwsh') and value == field['original']):
            raise ValueError(f'{label}: give the whole path, starting with the drive.')
    return value


def found(field):
    """True or False for a place that has to be there; None if there is nothing to look for."""
    value = field['value']
    if field['kind'] not in ('file', 'folder') or field['name'] in ('work', 'output'):
        return None                         # the tool makes these two itself
    if not value:
        return None if field['optional'] else False
    if field['name'] in ('git', 'pwsh') and Path(value).parent == Path('.'):
        return None                         # Windows looks for it
    if field['name'] == 'keys':
        return Path(value).exists()         # the folder, or the file in it
    return Path(value).is_file() if field['kind'] == 'file' else Path(value).is_dir()
