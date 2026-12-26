# Build the PS5 title of game version 13.0.5 yourself

This tool makes a PS5 homebrew title from **your own copy** of the game. You give it your game files; it translates the game's program, compiles it together
with the port's source and puts a finished folder in place. No part of the game comes with the tool, and nothing that it makes may be passed on.

**State:** the tool as a whole has not been run from start to end yet. `GAPS-build.md` says what is still missing before it can be released.

## What you need

- Windows 10 or 11, 64 bit, 16 GB of memory (32 GB is better), about 100 GB free on one drive.
- The base game, the update 13.0.5, the DLC packages if you have them, and your keys and firmware. All from your own console.
- Git for Windows, and Python 3.12 or later with these modules:

      python -m pip install pillow pycryptodomex meson==1.12.1 ninja==1.13.2

  With a Python older than 3.14 also `zstandard`.

- Microsoft's Build Tools for Visual Studio with the C++ tools and a Windows SDK. The programs that make the shaders on the PC need their headers and libraries.
- The folder `deps`: the compiler, the PS5 SDK, the link tools and the Vulkan driver. See the next part.
- A connection to the network for the first run, or the files named in "Without a network".
- A PS5 that starts homebrew titles. The tool itself never contacts a console.

## The folder `deps`

It is the folder `longshot_oberon/deps` of release 3.3.0 of [longshot-oberon](https://github.com/rimidalv333/longshot-oberon) (GPL-3.0). The release that this tool
was tried with is `longshot-oberon-3.3.0-bugfix.zip`, SHA-256 `0f5d981b514f40dbbb11f914deb9e8e871fe14bb1c28ff0887d22751365ea69e`. Unpack it and name the folder as
`deps`. Only these parts of it are used. Each is public, so the folder can also be put together by hand, with the same places:

| Place in `deps` | What it is | Where it comes from | Licence |
|---|---|---|---|
| `windows/llvm`, `llvm/lib/clang/18` | LLVM and Clang 18.1.8 for Windows, and `libclang_rt.builtins-x86_64.a` of the Linux build | the release `llvmorg-18.1.8` of github.com/llvm/llvm-project | Apache-2.0 WITH LLVM-exception |
| `ps5-payload-sdk` | headers and link libraries of the PS5 | github.com/mihawk-99/PS5_PayloadSDK at `55a2de04e3364f0a6c8d6c337dc95436cf091ef0`, on ps5-payload-dev/sdk v0.42 | GPL-3.0-or-later |
| `PS5_Vulkan` | start code, link scripts, `runtime/libc.prx` (made by its `make libc`) | github.com/mihawk-99/PS5_Vulkan at `7f492b4c6f67a4e8c8c67a4272cfeef22abea9cc` | GPL-3.0-or-later |
| `windows/bin/ps5-native-tool.exe` | makes a PS5 program of the linked one | `tooling/native` of the same PS5_Vulkan, with zlib 1.3.1 | GPL-3.0-or-later |
| `PS5_Vulkan/.deps/native/radv-release` | the Vulkan driver RADV | github.com/mihawk-99/PS5_Mesa at `0f86253f674c425052948eb3cb116c81e646a734`, made by `tools/build-radv.sh release` of PS5_Vulkan | MIT and others |

s40 looks at all of them and compares the compiler's version and the hashes of `libc.prx` and the driver. A `libc.prx` that you make yourself has to have the
published hash. A driver that you make yourself has to have the hash in its own `PROVENANCE.txt`.

## What the tool fetches

Stage s46 gets these by itself, each at one version, checked by its commit id or SHA-256. The changes for the PS5 are in `patches`.

| What | From | Changed by |
|---|---|---|
| DXVK 3.1.1 with its submodules | github.com/doitsujin/dxvk | `patches/dxvk-3.1.1.patch`, `patches/libdisplay-info.patch` |
| AMD FidelityFX SDK 1.1.4, eight of its folders | github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK | `patches/fidelityfx-1.1.4.patch` |
| vkd3d 2.1 | dl.winehq.org | - |
| SPIRV-Headers vulkan-sdk-1.4.363.0 | github.com/KhronosGroup/SPIRV-Headers | - |
| win_flex and win_bison 2.5.25 | github.com/lexxmark/winflexbison | - |
| glslang 16.7.0 | github.com/KhronosGroup/glslang | - |

**Without a network:** put the four archives into a folder, under the names in `parts.py`, and name it as `downloads`. Name a git clone of DXVK v3.1.1 with its submodules
as `dxvk`, and an unchanged git checkout of the FidelityFX SDK v1.1.4 as `fsr_sdk`. Both are only read.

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

## One build for every screen

There is one program. It gives the console a picture of 3840x2160; the console makes it smaller for a screen without 4K.
On a screen with 120 Hz it puts out 120 Hz, otherwise 60 Hz.

| In the settings menu | What it does in this build |
|---|---|
| Resolution | The size that the game draws at: 3840x2160 (at the start), 2560x1440 or 1920x1080. A change is saved at once and used after closing and starting the game again |
| Upscaling, FSR sharpness | How a picture smaller than 3840x2160 is scaled to it: with FSR 1, or a plain stretch. Not used at 3840x2160 |
| Frame generation | On or off, off at the start. It works at all three resolutions and needs a screen with 120 Hz; without one the menu says so and it does nothing |
| Native AA | On or off, off at the start. It needs a screen with 120 Hz and the resolution 3840x2160; without them the menu says so and it does nothing |

## The stages of this part

| Stage | Does |
|---|---|
| s40 | checks the tools: are they there, are they the right versions |
| s45 | gets the port's source at one exact commit |
| s46 | fetches DXVK, the FidelityFX SDK, vkd3d and three small build tools, and applies the patches |
| s47 | compiles DXVK, vkd3d, the codecs and FSR; about five minutes |
| s50 | compiles the runtime, the part that stands in for the game's own console |
| s52 | compiles a few single files: the driver's loader and the changed parts of DXVK |
| s55 | links the program. It stops if the program is too large to start on the console |
| s60 | puts the application folder together, with a fake signature |
| s65 | only with `package = true`: makes one `.pkg` file of the folder. Always runs last |

s40 to s47 come before all others: they need no game, so a missing tool shows at once. The stages s10 to s39 unpack and translate the game; s70 and later make the shaders.

## When something goes wrong

- The last line that starts with `==` names the stage and says why it stopped. The full output is in `<work>\logs`.
- "the program needs ... bytes to load": the console does not start a program of that size. Do not try to go around this check.
- "is older than its source": run the tool again from the start; it finds out what has to be made again.
- To start over, delete the `work` folder. Your game files are not in it.
- Files in the application folder are the same files as in `work`, not copies. Never edit them.

## Rules

- Never share the output folder, a package or anything from `work`: they hold the game.
- A package has a fake signature and only installs on a console with homebrew enabled.
- The tool and the port are under the GNU General Public License, version 3 or later. The other parts have their own licences; `s40` lists them.
