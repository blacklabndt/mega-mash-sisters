# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes <output>/INSTALL.md: what to copy to the console and where to, for the folders that this build made.

It names only folders inside the output folder and on the console, no place on this computer.
"""
import common
import shader_common as S
from common import Problem

NAME = 'Write how to put it on the console'
OPTIONS = ('title_id', 'title_name', 'data_folder', 'package', 'package_full')


def guide(cfg):
    return cfg.output / 'INSTALL.md'


def inputs(cfg):
    p = S.Places(cfg)
    return [cfg.app / 'eboot.bin', p.pack, p.scenes]


def outputs(cfg):
    return [guide(cfg)]


def amount(size):
    if size is None:
        return 'not made yet'
    return f'{size / 1e9:.1f} GB' if size >= 1e9 else f'{size / 1e6:.1f} MB'


def size_of(path):
    return path.stat().st_size if path.is_file() else None


def text(cfg, app_size, app_files, pack_size, scenes_size):
    title, data = cfg.title_id, cfg.data_folder.rstrip('/')
    full = cfg.package_full
    package = f"""
## Way B: the package

`package` has one folder with a `.pkg` file in it. {'It holds the whole title with the game data.' if full else 'It holds the program only; the `data` folder of `' + title + '` has to be on the console as well, so the folder way is simpler.'}

1. Copy the `.pkg` file to the console or to a USB drive.
2. Install it with a package installer that takes fake-signed packages.
3. Do step 3 of way A: the shader files are not in the package.

If the title is already there as a folder (way A), delete that title from the home screen first. Its saves are kept in another place, see below.
""" if cfg.package else """
A package (`.pkg`) was not asked for. To get one, set `package = true` in the settings and run the tool again.
"""
    return f"""# Putting it on the console

Title: {cfg.title_name} (`{title}`). You need a console that starts homebrew titles, and a program that copies files to it.
There is one build for every screen. It puts out 3840x2160; the console makes it smaller for a screen without 4K. The size that the game draws at
is in the settings menu (3840x2160 at the start) and changes after closing and starting the game again. Frame generation and Native AA are there too,
both off at the start, and need a screen with 120 Hz; Native AA also needs the resolution 3840x2160.
Close the game on the console before you copy anything.

**Everything in this folder is made from your own copy of the game. It is for you alone. Never share any of it.**

| In this folder | Goes to, on the console | Size |
|---|---|---|
| `{title}` (the whole folder) | your folder for homebrew titles, for example `/data/homebrew/{title}` | {amount(app_size)}, {app_files} files |
| `console-data/{S.PACK_NAME}` | `{data}/dump/{S.PACK_NAME}` | {amount(pack_size)} |
| `console-data/{S.SCENES_NAME}` | `{data}/dump/{S.SCENES_NAME}` | {amount(scenes_size)} |

About {(app_size + (pack_size or 0)) / 1e9 + 1:.0f} GB have to be free on the console, and a little more for what the game writes.

## Way A: the folder

1. Copy the whole folder `{title}`. Keep its folders as they are: `eboot.bin`, `sce_sys`, `sce_module` and `data`.
2. Add it to the home screen with the tool that you use for homebrew folders.
3. Make the folder `{data}/dump` on the console if it is not there, and copy the two files of `console-data` into it. Keep their names.
4. Compare the sizes on the console with the table. A copy that broke off has to be made again.
5. Start the title.

Step 3 is not needed to start the game. Without the first file the console makes every shader when it is first needed: a long black
screen at the start, then stutter. Without the second one some backgrounds stay black for a few seconds the first time.
The very first start with both files prepares the most used shaders and takes longer than later ones.
{package}
## Saves

The game writes everything below `{data}`. Nothing of it is inside the title's own folder.

| Folder on the console | What it is |
|---|---|
| `{data}/save` | **your saves. Copy this folder to a safe place before you change anything** |
| `{data}/config` | your settings |
| `{data}/album`, `{data}/screenshots` | pictures from the game |
| `{data}/dump` | the two shader files, and shaders that the console made itself |
| `{data}/ssbu.log`, `{data}/startup.log`, `{data}/reports` | logs, for looking into a problem |

## A later build

- Copy the new `{title}` folder over the old one. Your saves stay, they are in `{data}`.
- Copy the files of `console-data` again only if they changed. Always replace both together: the second one belongs to the first.

## Taking it away

Delete the title from the home screen, then the folder that you copied. `{data}` holds your saves: delete it only if you do not want them any more.
"""


def run(cfg, log):
    p = S.Places(cfg)
    if cfg.dry_run:
        log(f'would write {guide(cfg)}')
        return
    if not (cfg.app / 'eboot.bin').is_file():
        raise Problem('there is no application folder yet; stage s60 makes it')
    known = common.read_json(cfg.output / 'staged.json') or {}
    if 'bytes' not in known:
        raise Problem('staged.json of stage s60 is missing; run that stage again')
    pack, scenes = size_of(p.pack), size_of(p.scenes)
    if pack is None or scenes is None:
        log('note: the shader files are not made yet; run this stage again after them')
    common.write_new(guide(cfg), text(cfg, known['bytes'], known['files'], pack, scenes))
    log('INSTALL.md says which folder goes where on the console')


def check(cfg):
    if not guide(cfg).is_file():
        return ['INSTALL.md is missing']
    said = guide(cfg).read_text(encoding='utf-8')
    if f'`{cfg.title_id}`' not in said or f'`{cfg.data_folder.rstrip("/")}/save`' not in said:
        return ['INSTALL.md is of another build']
    p = S.Places(cfg)
    if 'not made yet' in said:
        return ['INSTALL.md was written before the shader files were made'] if p.pack.is_file() and p.scenes.is_file() else \
            ['warning: INSTALL.md was written without the shader files']
    return []
