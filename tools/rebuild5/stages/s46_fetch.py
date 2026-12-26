# SPDX-License-Identifier: GPL-3.0-or-later
"""Gets the public sources that the libraries are made of, each at one pinned version, into work/external.

    dxvk           git, by commit, with its submodules; then patches/dxvk-3.1.1.patch and patches/libdisplay-info.patch
    fidelityfx     git, by commit, only the folders that are used
    the others     archives, each checked by its SHA-256

The versions and addresses are in parts.py. This is the only stage that uses the network, apart from s45 with port_url. Without a network,
name copies in the toml:
    dxvk           a git clone of DXVK that has the pinned commit and its submodules. It is only read
    fsr_sdk        a git checkout of the FidelityFX SDK at v1.1.4 with nothing changed. It is used where it is, and only read
    downloads      a folder with the archives, under the names in parts.py
"""
import hashlib
import tarfile
import urllib.request
import zipfile
from pathlib import Path, PurePosixPath

import common
import parts
from common import Problem

NAME = 'Get DXVK, the FidelityFX SDK, vkd3d and their build tools'
OPTIONS = ('dxvk', 'fsr_sdk', 'downloads')
DXVK_PATCHES = {'': 'dxvk-3.1.1.patch', 'subprojects/libdisplay-info': 'libdisplay-info.patch'}


def record(cfg):
    return cfg.external / 'external.json'


def wanted(cfg):
    """What has to be in work/external, as text. When this changes, the thing is made again."""
    patches = [common.sha256(parts.PATCHES / n) for n in DXVK_PATCHES.values()]
    found = {'dxvk': ' '.join([parts.DXVK.commit, *(p.commit for p in parts.DXVK_PARTS), *patches])}
    if not cfg.fsr_sdk:
        found['fidelityfx'] = ' '.join([parts.FSR.commit, *parts.FSR_FOLDERS])
    return found | {a.folder: a.sha256 for a in parts.ARCHIVE_FILES}


def inputs(cfg):
    return [parts.PATCHES / n for n in DXVK_PATCHES.values()]


def outputs(cfg):
    return [record(cfg)]


def git(cfg, log, place, *words, quiet=True):
    # The ceiling keeps git from taking a repository around the work folder for this one.
    common.run(cfg, log, [cfg.git, '-c', 'advice.detachedHead=false', '-C', place, *words], env={'GIT_CEILING_DIRECTORIES': str(cfg.external), 'GIT_TERMINAL_PROMPT': '0'},
               name='external', quiet=quiet)


def head(cfg, place):
    return common.output_of([cfg.git, '--no-optional-locks', '-C', place, 'rev-parse', '--verify', 'HEAD^{commit}']).strip()


def checkout(cfg, log, place, url, commit, tag=None, folders=(), local=False):
    """One commit of a repository, without its history. git checks every file against the commit id."""
    if not cfg.dry_run:
        place.mkdir(parents=True, exist_ok=True)
    git(cfg, log, place, 'init', '--quiet')
    for name, value in (('core.autocrlf', 'false'), ('core.longpaths', 'true')):
        git(cfg, log, place, 'config', name, value)
    git(cfg, log, place, 'remote', 'add', 'origin', url)
    only = ['--filter=blob:none'] if folders and not local else []      # then only the files that are checked out are fetched
    git(cfg, log, place, 'fetch', '--quiet', *(['--update-shallow'] if local else ['--depth', '1']), *only, '--no-tags', 'origin',
        f'refs/tags/{tag}:refs/tags/{tag}' if tag else commit)
    if folders:
        git(cfg, log, place, 'sparse-checkout', 'set', *folders)
    git(cfg, log, place, 'checkout', '--quiet', '--detach', commit)
    if not cfg.dry_run and head(cfg, place) != commit:
        raise Problem(f'{place} is not at commit {commit}')


def get_dxvk(cfg, log, place):
    def origin(part):
        return cfg.dxvk / part.place if cfg.dxvk else part.url
    checkout(cfg, log, place, origin(parts.DXVK), parts.DXVK.commit, tag=parts.DXVK_TAG, local=bool(cfg.dxvk))
    for part in parts.DXVK_PARTS:
        if not cfg.dry_run:
            named = common.output_of([cfg.git, '--no-optional-locks', '-C', (place / part.place).parent, 'ls-tree', 'HEAD', Path(part.place).name]).split()
            if part.commit not in named:
                raise Problem(f'DXVK names another commit for {part.place} than {part.commit[:12]}')
        checkout(cfg, log, place / part.place, origin(part), part.commit, local=bool(cfg.dxvk))
    for where, patch in DXVK_PATCHES.items():
        git(cfg, log, place / where, 'apply', '--whitespace=nowarn', parts.PATCHES / patch)


def get_archive(cfg, log, archive, place):
    file = cfg.downloads / archive.file if cfg.downloads else None
    if not file or not file.is_file():
        file = cfg.external / 'downloads' / archive.file
        if not file.is_file():
            log(('would download ' if cfg.dry_run else 'downloading ') + archive.url)
            if cfg.dry_run:
                return
            try:
                with urllib.request.urlopen(archive.url, timeout=60) as answer:
                    common.write_new(file, answer.read())
            except OSError as error:
                raise Problem(f'{archive.url} cannot be downloaded: {error}. Put the file into a folder and name that folder as downloads in the toml') from None
    if cfg.dry_run:
        log(f'would unpack {file}')
        return
    data = file.read_bytes()
    if (found := hashlib.sha256(data).hexdigest()) != archive.sha256:
        raise Problem(f'{file} is not the pinned file: its SHA-256 is {found[:12]}..., not {archive.sha256[:12]}...')

    def dest(name):
        """Where a file of the archive goes, or None for one outside the wanted folder."""
        path = PurePosixPath(name)
        if path.is_absolute() or '..' in path.parts or ':' in name or '\\' in name:
            raise Problem(f'{file.name}: {name} is not a plain name')
        if archive.top:
            if path.parts[:1] != (archive.top,) or len(path.parts) < 2:
                return None
            path = PurePosixPath(*path.parts[1:])
        return place / path
    if file.suffix == '.zip':
        with zipfile.ZipFile(file) as source:
            for name in source.namelist():
                if not name.endswith('/') and (target := dest(name)):
                    common.write_new(target, source.read(name))
    else:
        with tarfile.open(file) as source:
            for member in source:                       # links are left out; none of the used files is one
                if member.isfile() and (target := dest(member.name)):
                    common.write_new(target, source.extractfile(member).read())


def sdk_problem(cfg):
    """What is wrong with the checkout that the toml names, or None."""
    if not (cfg.fsr_sdk / '.git').exists():
        return f'fsr_sdk {cfg.fsr_sdk} is not a git checkout, so it cannot be compared with the pinned version'
    if head(cfg, cfg.fsr_sdk) != parts.FSR.commit:
        return f'fsr_sdk is not at {parts.FSR_TAG} ({parts.FSR.commit[:12]})'
    if common.output_of([cfg.git, '--no-optional-locks', '-C', cfg.fsr_sdk, 'status', '--porcelain', '--', *parts.FSR_FOLDERS]).strip():
        return 'fsr_sdk has changed files'
    return None


def run(cfg, log):
    if cfg.fsr_sdk and (wrong := sdk_problem(cfg)):
        raise Problem(wrong)
    common.own(cfg, cfg.external)
    have = common.read_json(record(cfg)) or {}
    for name, version in wanted(cfg).items():
        place = cfg.external / name
        if have.get(name) == version and place.is_dir():
            continue
        if place.exists():
            common.put_aside(place, log, cfg.dry_run)
        if name == 'dxvk':
            get_dxvk(cfg, log, place)
        elif name == 'fidelityfx':
            checkout(cfg, log, place, parts.FSR.url, parts.FSR.commit, tag=parts.FSR_TAG, folders=parts.FSR_FOLDERS)
        else:
            get_archive(cfg, log, next(a for a in parts.ARCHIVE_FILES if a.folder == name), place)
        if not cfg.dry_run:
            have[name] = version
            common.write_json(record(cfg), have)
            log(f'{name}: there')
    if not cfg.dry_run:
        common.write_json(record(cfg), have)            # also when nothing changed: it has to be newer than the patches


def check(cfg):
    have = common.read_json(record(cfg)) or {}
    late = [n for n, version in wanted(cfg).items() if have.get(n) != version]
    if late:
        return ['not fetched yet, or of another version: ' + ', '.join(late)]
    return [f'{tool.name}: {file} is missing. Source: {tool.origin}' for tool in parts.fetched(cfg) for file in tool.files if not file.is_file()]
