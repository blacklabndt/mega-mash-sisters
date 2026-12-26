# SPDX-License-Identifier: GPL-3.0-or-later
"""The port's source at one exact commit, unpacked into work/source.

Two ways, by the toml:
    port_source     a git repository on this PC (a clone, or one that comes with the tool)
    port_url        a public repository. It is fetched into work/port.git the first time, with git, and only from there afterwards
port_commit is always the full 40-digit id. It is what makes the result repeatable: git checks every file against it.

The files are taken with "git archive", so changes that are not committed never get in. A file whose content is already right is left
alone, with its time: moving to a commit that changes three files only repeats the stages that use those three.
dump/ and build/ in the same folder belong to the stages that unpack and translate the game; this stage does not touch them.
"""
import re
import subprocess
import tarfile
from pathlib import Path, PurePosixPath

import common
from common import Problem

NAME = 'Get the port\'s source at the pinned commit'
OPTIONS = ('port_commit',)
MUST_HAVE = ['LICENSE', 'NOTICE.md', 'runtime/recomp.h', 'runtime/ps5/boot.c', 'runtime/ps5/dxvk/radv_loader.cpp', 'runtime/ps5/fg/fsr/aa.cpp',
             'tools/ps5/build_runtime.py', 'tools/recomp.py', 'tools/build_game.py']
GAME_FOLDERS = ('dump', 'build')            # made from the game, never part of the source


def record(cfg):
    return cfg.work / 'source.json'


def inputs(cfg):
    return []                               # the commit id says it all


def outputs(cfg):
    return [record(cfg)]


def commit_of(cfg):
    commit = str(cfg.port_commit or '').strip().lower()
    if not re.fullmatch(r'[0-9a-f]{40}', commit):
        raise Problem('port_commit has to be the full 40-digit id of a commit of the port\'s source')
    return commit


def repository(cfg, log):
    """The local repository to read from."""
    if cfg.port_source:
        if not cfg.port_source.exists():
            raise Problem(f'port_source {cfg.port_source} is missing')
        return cfg.port_source
    if not cfg.port_url:
        raise Problem('neither port_source nor port_url is set: the tool does not know where the port\'s source is')
    if not re.match(r'https://[^\s@]+$', cfg.port_url):
        raise Problem('port_url has to be a plain https:// address')
    place = cfg.work / 'port.git'
    commit = commit_of(cfg)
    if not (place / 'HEAD').is_file():
        common.run(cfg, log, [cfg.git, 'init', '--bare', '--quiet', place], name='source')
    if cfg.dry_run or not has(cfg, place, commit):
        # Only this commit, not the history. The server has to allow a fetch by id; GitHub does.
        common.run(cfg, log, [cfg.git, '-C', place, 'fetch', '--depth', '1', '--no-tags', cfg.port_url, commit], name='source')
    return place


def has(cfg, place, commit):
    try:
        return common.output_of([cfg.git, '--no-optional-locks', '-C', place, 'rev-parse', '--verify', '--quiet', commit + '^{commit}']).strip() == commit
    except Problem:
        return False


def unpack(cfg, place, commit, log):
    """Writes what differs. Returns the list of files."""
    top, names, written = cfg.source_tree, [], 0
    command = [str(cfg.git), '--no-optional-locks', '-C', str(place), 'archive', '--format=tar', commit]
    with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as git:
        with tarfile.open(fileobj=git.stdout, mode='r|') as tar:
            for member in tar:
                name = PurePosixPath(member.name)
                if member.isdir():
                    continue
                if not member.isfile() or name.is_absolute() or '..' in name.parts or ':' in member.name:
                    raise Problem(f'{member.name} in the source is not a plain file')
                if name.parts[0] in GAME_FOLDERS:
                    raise Problem(f'{member.name}: the source must not have files in {name.parts[0]}/, that folder is for the game')
                data, dest = tar.extractfile(member).read(), top / name
                names.append(name.as_posix())
                if not dest.is_file() or dest.stat().st_size != len(data) or dest.read_bytes() != data:
                    common.write_new(common.own(cfg, dest), data)
                    written += 1
        git.stdout.read()                   # the padding after the last file; git waits until it is taken
        message = git.stderr.read().decode('utf-8', 'replace').strip()
    if git.returncode or not names:
        raise Problem(f'git archive failed: {message or "no files"}')
    log(f'{len(names)} files, {written} of them new or changed')
    return names


def get_source(cfg, log):
    """Makes work/source be the pinned commit. Other stages may call it; it does nothing if it is already so."""
    commit = commit_of(cfg)
    old = common.read_json(record(cfg)) or {}
    if old.get('commit') == commit and not check(cfg):
        return cfg.source_tree
    place = repository(cfg, log)
    if cfg.dry_run:
        if cfg.port_source and not has(cfg, place, commit):
            raise Problem(f'{place} has no commit {commit}')
        log(f'would unpack commit {commit[:12]} of {place} into {cfg.source_tree}')
        return cfg.source_tree
    if not has(cfg, place, commit):
        raise Problem(f'{place} has no commit {commit}')
    common.own(cfg, cfg.source_tree)
    record(cfg).unlink(missing_ok=True)
    when = common.output_of([cfg.git, '--no-optional-locks', '-C', place, 'show', '-s', '--format=%cI', commit]).strip()
    names = unpack(cfg, place, commit, log)
    for name in sorted(set(old.get('files', [])) - set(names)):     # files of the earlier commit that are gone in this one
        (cfg.source_tree / name).unlink(missing_ok=True)
    common.write_json(record(cfg), {'commit': commit, 'date': when, 'url': cfg.port_url, 'files': names})
    return cfg.source_tree


def run(cfg, log):
    get_source(cfg, log)


def check(cfg):
    now = common.read_json(record(cfg))
    if not now:
        return ['the port\'s source has not been unpacked']
    if now['commit'] != str(cfg.port_commit).strip().lower():
        return [f'the source is of commit {now["commit"][:12]}, not of {str(cfg.port_commit)[:12]}']
    lost = [n for n in now['files'] if not (cfg.source_tree / n).is_file()]
    found = [f'{len(lost)} files of the source are missing, the first is {lost[0]}'] if lost else []
    return found + [f'the source has no {n}: is it the port?' for n in MUST_HAVE if n not in now['files']]
