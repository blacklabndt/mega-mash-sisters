# SPDX-License-Identifier: GPL-3.0-or-later
"""Looks for things that must not be published, in this tool's folder and in every folder or file that is given.

    python -B tools/prepublish_scan.py [--names FILE | --no-names] [--only] [FOLDER ...]

It only reads, and it says file, line and kind of a finding, never the text that was found: the output can be shown to anyone.
Exit code 0: nothing found. 1: findings. 2: it could not look.

    private path        a place on somebody's computer
    user name           the name with which you are logged in to Windows, and the name of this computer
    personal name       a line of the list of names, see below
    e-mail address
    product name        an assistant or a model that writes code
    time zone           a recorded time with its distance from UTC, which tells where it was written
    key                 something that looks like a key, a token or a file of them
    game file           made from the game, or a program or library that has to be looked at: by name, first bytes or size
    leftover            __pycache__, .pyc, node_modules, .git, logs, the window's own data

The list of names holds what nobody else should read, so it is never in the folder that is published. It is a text file with one name in
a line; "#" starts a comment. Capital letters do not matter, and only whole words count. Without --names it is prepublish-names.txt in
the folder that holds the tool's folder; "--names -" reads it from the input. A missing list is a finding, unless you say --no-names.
"""
import argparse
import codecs
import os
import platform
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
BIG = 3_000_000                 # bytes. No source of this tool is as large
SHOWN = 20                      # lines of one kind in one file

# The words are turned by 13 letters, so that this file does not contain what it looks for.
WORDS = [codecs.decode(w, 'rot13') for w in (
    r'pynhqr', r'naguebcvp', r'bcranv', r'pungtcg', r'tcg-?\d', r'pbqrk\w*', r'pbcvybg', r'trzvav', r'qrrcfrrx', r'tebx', r'zvfgeny',
    r'yynzn-?\d', r'bcraebhgre', r'fbaarg', r'unvxh', r'snoyr', r'bcrarqvgbe', r'jvaqfhes', r'nvqre', r'phefbe nv', r'ynathntr zbqry', r'yyz',
    r'pungobg', r'nv[- ](?:nffvfgnag|ntrag|zbqry|trarengrq|jevggra)', r'(?:ol|jvgu|sebz) na? nv', r'fho-?ntrag')]
# This name is also that of a codec, so it only counts with the numbers of the model or next to the maker's name.
WORDS.append(codecs.decode(r'bchf[- ]?[3-9](?:\.\d)?(?![\d.])', 'rot13'))
WORD = re.compile(r'(?<![A-Za-z])(?:' + '|'.join(re.sub(r'\\([a-z])', lambda m: '\\' + codecs.decode(m[1], 'rot13'), w) for w in WORDS) + r')(?![A-Za-z])', re.I)

DRIVE = re.compile(r'(?<![A-Za-z0-9\\])([A-Za-z]):[\\/]{1,2}([\w .-]{2,40})')
# Places that every Windows has, and those that the examples use.
COMMON = {'windows', 'program files', 'games', 'my-game', 'rebuild5', 'my-picture.png', '...'}
HOMES = re.compile(r'(?:(?<![A-Za-z0-9])[A-Za-z]:[\\/]{1,2}|(?<![\w.:/-])/(?:[a-z]/)?)(?:Users|home)[\\/]{1,2}(?!(?:Public|name|you|<|%|\$|\.\.\.))[\w.-]+|(?<![\w.:/-])/root/\w', re.I)
MAIL = re.compile(r'(?<![\w.+-])[\w.+-]+@(?:[\w-]+\.)+([A-Za-z]{2,12})(?![\w-])')
NOT_MAIL = {'png', 'jpg', 'svg', 'js', 'ts', 'css', 'json', 'dll', 'exe', 'py'}
ZONE = re.compile(r'\d{4}-\d\d-\d\d[T ]\d\d:?\d\d(?::?\d\d(?:\.\d+)?)?\s?[+-](?!00:?00)\d\d:?\d\d(?!\d)|(?<!\d)\d\d:\d\d:\d\d (?:\d{4} )?[+-](?!0000)\d{4}(?!\d)')
KEYS = [
    re.compile(r'-----BEGIN [A-Z ]*PRIVATE KEY'),
    re.compile(r'^\s*[a-z]\w*\s*=\s*[0-9a-fA-F]{32}(?:[0-9a-fA-F]{16}|[0-9a-fA-F]{32})?\s*$'),                       # name = hex, as in the console's key files
    re.compile(r'''(?:^|[^a-z])\w*(?:key|_iv|secret|token|passwo?r?d|passphrase|keyset)\w*["']?\s*[:=]\s*(?:bytes\.fromhex\(|b)?["'][0-9a-fA-F+/=]{32,}["']''', re.I),
    re.compile(r'''(?:key|_iv|secret|exponent|modulus|prime)\w*(?:\[\w*\])*\s*=\s*[\[({]?\s*(?:0x[0-9a-fA-F]{2},\s*){8,}''', re.I),
    re.compile(r'''(?:key|_iv|secret|exponent|modulus|prime)\w*\s*=.*(?:\\x[0-9a-fA-F]{2}){12,}''', re.I),
    re.compile(r'(?<!\w)(?:gh[pousr]_\w{30,}|github_pat_\w{30,}|npm_\w{30,}|sk-[\w-]{30,}|AKIA[0-9A-Z]{16})')]
KEY_FILES = re.compile(r'(?:.*\.keys|.*debug_keys.*|.*\.(?:pem|pfx|p12|key)|id_(?:rsa|ed25519|ecdsa).*|\.env(?:\..*)?|.*credentials.*)', re.I)

GAME_ENDINGS = {'.pak', '.dxbc', '.dxil', '.romfs', '.nsp', '.nsz', '.xci', '.nca', '.nro', '.nso', '.npdm', '.pkg', '.pfs', '.arc', '.bfttf', '.bntx', '.nutexb',
                '.nushdb', '.eff', '.prc', '.nus3audio', '.nus3bank', '.webm', '.h264', '.tik', '.cert'}
BUILT_ENDINGS = {'.exe', '.dll', '.o', '.obj', '.a', '.lib', '.so', '.elf', '.prx', '.sprx', '.self', '.pdb'}
GAME_NAMES = re.compile(r'(?:eboot\.bin|romfs.*\.bin|.*\.reloc\.bin|shadercache.*|programs\.pack|icon0\.png|staged\.json|PP?SA\d{5})', re.I)
MAGIC = {b'NSO0': 0, b'NRO0': 16, b'PFS0': 0, b'HFS0': 0, b'NCA3': 0x200, b'HEAD': 0x100, b'DXBC': 0, b'SSBUDXBC': 0, b'SSBUSCEN': 0, b'SAOT': 0, b'\x7fCNT': 0, b'\x7fFIH': 0,
         b'\x7fELF': 0, b'\x4f\x15\x3d\x1d': 0, b'\x54\x14\xf5\xee': 0, b'BNTX': 0, b'MZ': 0, b'!<arch>': 0, b'!<thin>': 0, b'OTTO': 0, b'\x00\x01\x00\x00\x00': 0, b'PK\x03\x04': 0}
GENERATED = re.compile(r'^(?:static |const )*(?:void f_[0-9a-f]{6,}\(Cpu \*c\)|\s*\{0x[0-9A-F]+ull, f_[0-9a-f]+\})', re.M)      # the C that is made of the game's code
LEFT_FOLDERS = {'__pycache__', 'node_modules', '.git', '.vs', '.vscode', '.idea', '.pytest_cache', '.mypy_cache'}
LEFT_ENDINGS = {'.pyc', '.pyo', '.log', '.tmp', '.bak', '.orig', '.rej', '.dmp', '.new', '.tsbuildinfo'}
LICENCE = re.compile(r'(?:licen[cs]es?|notice|copying|third-party|ofl)', re.I)          # these texts have to keep their authors' names and addresses


def own_names():
    found = {os.environ.get('USERNAME', ''), os.environ.get('USER', ''), Path.home().name, platform.node(), os.environ.get('COMPUTERNAME', '')}
    return {n for n in found if len(n) > 2 and n.lower() not in ('user', 'admin', 'administrator', 'root', 'owner')}


def matcher(names):
    return re.compile(r'(?<![A-Za-z])(?:' + '|'.join(map(re.escape, sorted(names))) + r')(?![A-Za-z])', re.I) if names else None


def words_file(text):
    return {w for line in text.splitlines() if (w := line.split('#')[0].strip())}


class Scan:
    def __init__(self, user, personal):
        self.user, self.personal = matcher(user), matcher(personal)
        self.found, self.notes, self.files = [], [], 0

    def report(self, kind, file, line=None, what='', note=False):
        entry = (kind, file, line, what)
        place = self.notes if note else self.found
        if entry not in place:
            place.append(entry)

    # ---- names and folders
    def tree(self, top):
        if top.is_file():
            self.file(top, top.name)
            return
        for base, folders, names in os.walk(top):
            for folder in sorted(folders):
                path = Path(base, folder)
                shown = path.relative_to(top).as_posix()
                if folder in LEFT_FOLDERS or shown == 'gui/data':
                    self.report('leftover', shown + '/')
                    if folder in LEFT_FOLDERS - {'__pycache__'}:
                        folders.remove(folder)                  # thousands of files that go anyway
                else:
                    self.name(shown, folder)
            for name in sorted(names):
                self.file(Path(base, name), Path(base, name).relative_to(top).as_posix())

    def name(self, shown, name):
        if GAME_NAMES.fullmatch(name):
            self.report('game file', shown, what='by its name')
        for kind, pattern in (('user name', self.user), ('personal name', self.personal), ('product name', WORD)):
            if pattern and pattern.search(name):
                self.report(kind, shown, what='in the name of the file')

    # ---- one file
    def file(self, path, shown):
        self.files += 1
        ending = path.suffix.lower()
        self.name(shown, path.name)
        if KEY_FILES.fullmatch(path.name):
            self.report('key', shown, what='a file of this name is not opened')
            return
        if ending in LEFT_ENDINGS:
            self.report('leftover', shown)
        if ending in GAME_ENDINGS:
            self.report('game file', shown, what='by its ending')
        elif ending in BUILT_ENDINGS:
            self.report('game file', shown, what='a built program or library')
        try:
            size = path.stat().st_size
            with open(path, 'rb') as stream:
                data = stream.read(BIG)
        except OSError as error:
            self.report('not read', shown, what=type(error).__name__)
            return
        if size > BIG:
            self.report('game file', shown, what=f'{size / 1e6:.0f} MB; only the first {BIG // 1_000_000} MB were read')
        for magic, place in MAGIC.items():
            if data[place:place + len(magic)] == magic:
                self.report('game file', shown, what='by its first bytes')
        if b'\0' in data[:8192]:
            self.binary(shown, data)
        else:
            self.text(shown, data.decode('utf-8', 'replace'), bool(LICENCE.search(shown)))

    def binary(self, shown, data):
        """Names and paths can be in a picture or a program too, also as 16-bit letters."""
        # Runs of 6 letters or more: a short word comes up in random bytes by chance
        runs = [m[0].decode('latin-1') for m in re.finditer(rb'[\x20-\x7e]{6,}', data)]
        runs += [m[0][::2].decode('latin-1') for m in re.finditer(rb'(?:[\x20-\x7e]\0){6,}', data)]
        for run in runs:
            self.line(shown, None, run, False)

    def text(self, shown, text, licence):
        if len(GENERATED.findall(text)) > 2:
            self.report('game file', shown, what='C made of the game\'s code')
        for number, line in enumerate(text.splitlines(), 1):
            self.line(shown, number, line, licence)

    def line(self, shown, number, line, licence):
        if HOMES.search(line) or any(m[2].strip().lower() not in COMMON for m in DRIVE.finditer(line)):
            self.report('private path', shown, number)
        if self.user and self.user.search(line):
            self.report('user name', shown, number)
        if self.personal and self.personal.search(line):
            self.report('personal name', shown, number)
        if any(m[1].lower() not in NOT_MAIL for m in MAIL.finditer(line)):
            self.report('e-mail address', shown, number, note=licence)
        if WORD.search(line):
            self.report('product name', shown, number)
        if ZONE.search(line):
            self.report('time zone', shown, number)
        if any(k.search(line) for k in KEYS):
            self.report('key', shown, number)

    def show(self):
        for title, entries in (('', self.found), ('note, in a licence text: ', self.notes)):
            places = {}
            for kind, file, line, what in entries:
                places.setdefault((kind, file, what), []).append(line)
            for (kind, file, what), lines in sorted(places.items(), key=lambda p: p[0]):
                lines = [str(n) for n in lines if n]
                more = f' and {len(lines) - SHOWN} more' if len(lines) > SHOWN else ''
                print(f'{title}{kind:15} {file}' + (f': line {", ".join(lines[:SHOWN])}{more}' if lines else '') + (f' ({what})' if what else ''))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folders', nargs='*', type=Path, help='further folders or files')
    parser.add_argument('--names', help='the list of names; - reads it from the input')
    parser.add_argument('--no-names', action='store_true', help='look without a list of names')
    parser.add_argument('--only', action='store_true', help="only the given folders, not the tool's own")
    args = parser.parse_args()
    tops = [Path(os.path.abspath(f)) for f in args.folders]
    if not args.only:
        tops.insert(0, HERE)
    if not tops or (missing := [f for f in tops if not f.exists()]):
        print('there is nothing to look at' if not tops else f'{missing[0]} does not exist')
        return 2
    personal, listed = set(), None
    if not args.no_names:
        if args.names == '-':
            personal = words_file(sys.stdin.read())
        else:
            listed = Path(os.path.abspath(args.names)) if args.names else HERE.parent / 'prepublish-names.txt'
            if any(listed == t or t in listed.parents for t in tops):
                print('The list of names is inside a folder that will be published. Move it out.')
                return 2
            if listed.is_file():
                personal = words_file(listed.read_text(encoding='utf-8-sig'))
    total = 0
    for top in tops:
        scan = Scan(own_names(), personal)
        scan.tree(top)
        print(f'-- {top.name}: {scan.files} files')
        scan.show()
        total += len(scan.found)
    if not personal and not args.no_names:
        print(f'personal name   the list of names is missing or empty{f" ({listed.name})" if listed else ""}: names were not looked for')
        total += 1
    print(f'\n{total} findings' if total else '\nnothing found')
    return 1 if total else 0


if __name__ == '__main__':
    raise SystemExit(main())
