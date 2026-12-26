# Build the PS5 title of game version 13.0.5 yourself

This tool makes a PS5 homebrew title from **your own copy** of the game. You give it your game files; it translates the game's program, compiles it together
with the port's source and puts a finished folder in place. No part of the game comes with the tool, and nothing that it makes may be passed on.

**State:** the tool as a whole has not been run from start to end yet. `GAPS-build.md` says what is still missing before it can be released.

## What you need

- Windows 10 or 11, 64 bit, 16 GB of memory (32 GB is better), about 100 GB free on one drive.
- The base game, the update 13.0.5, the DLC packages if you have them, and your keys and firmware. All from your own console.
- Python 3.12 or later with the module Pillow, and Git for Windows.
- The folders `deps` and `base` (and `amd-fsr31-sdk` for 4K 120 Hz). They hold the compiler, the PS5 SDK, the Vulkan driver, DXVK and the rest.
- A PS5 that starts homebrew titles. The tool itself never contacts a console.

## Steps

1. Copy `rebuild5.toml.example` to `rebuild5.toml`, open it in a text editor and fill in your paths. Each line says what it is.
2. See whether everything is there:

       python rebuild5.py run --only s40

   A missing piece is named, with what it is and where it comes from.
3. See what would be done, without doing it:

       python rebuild5.py run --dry-run

4. Build. This takes some hours, most of it for the game's code:

       python rebuild5.py run

   You can stop it with Ctrl+C and start it again with the same line. Finished stages are not repeated.
5. The result is the folder `<output>\<title_id>`. `INSTALL.md` beside it says what goes where on the console.

## Commands

| Command | What it does |
|---|---|
| `python rebuild5.py list` | shows the stages in order |
| `python rebuild5.py status` | shows what is finished and what is still to do, and why |
| `python rebuild5.py check` | looks whether each stage's results are there and valid; changes nothing |
| `python rebuild5.py run` | runs what is still to do |
| `run --from s50` / `--to s60` / `--only s55` | only a part of the stages |
| `run --force` | also repeats finished stages |
| `run --dry-run` | only says what would be done |

`--config FILE` uses another settings file. A stage runs again by itself when one of its files or options has changed.

## The two variants

| `variant` | Picture | Notes |
|---|---|---|
| `1080` | 1920x1080, 60 Hz | the simpler one; start with it |
| `4k120` | 3840x2160, 120 Hz | has frame generation and Native AA in the settings menu, both off at the start. Needs a screen with 120 Hz |

Change the word in the settings and run the tool again: the game's code is not compiled a second time, only the link and the folder are made again.

## The stages of this part

| Stage | Does |
|---|---|
| s40 | checks the tools: are they there, are they the right versions |
| s45 | gets the port's source at one exact commit |
| s47 | DXVK, vkd3d, the codecs and FSR: takes the finished ones, or compiles them with `libraries = 'build'` |
| s50 | compiles the runtime, the part that stands in for the game's own console |
| s52 | compiles a few single files: the driver's loader and the changed parts of DXVK |
| s55 | links the program. It stops if the program is too large to start on the console |
| s60 | puts the application folder together, with a fake signature |
| s65 | only with `package = true`: makes one `.pkg` file of the folder. Always runs last |

s40 and s45 come before all others, because every stage needs them. The stages s10 to s39 unpack and translate the game; s70 and later make the shaders.

## When something goes wrong

- The last line that starts with `==` names the stage and says why it stopped. The full output is in `<work>\logs`.
- "the program needs ... bytes to load": the console does not start a program of that size. Do not try to go around this check.
- "is older than its source": run the tool again from the start; it finds out what has to be made again.
- To start over, delete the `work` folder. Your game files are not in it. If you used `libraries = 'build'`, first run
  `python <base>\rebuild\worktree.py --remove --work <work>\libraries`: that folder has links to the toolchain, and they have to go first.
- Files in the application folder are the same files as in `work`, not copies. Never edit them.

## Rules

- Never share the output folder, a package or anything from `work`: they hold the game.
- A package has a fake signature and only installs on a console with homebrew enabled.
- The tool and the port are under the GNU General Public License, version 3 or later. The other parts have their own licences; `s40` lists them.
