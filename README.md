# Mega Mash Sisters: the PS5 port

**This repository is a PS5 port based on [OpenSmash-Ultimate](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate); it is not that project's
PC release, and that project's own README follows below, unchanged.**

<img src="docs/ps5/icon.png" width="160" alt="The port's icon">

OpenSmash-Ultimate turns your own copy of *Super Smash Bros. Ultimate* (version 13.0.5) into a native program. This repository has its whole
source with the changes for the PS5 on top. There is no download of this port: the downloads, website, Discord and bug form in the lower README
belong to OpenSmash-Ultimate and know nothing of the port. Of the CI workflows it lists, only the check for game data runs here; its PC builds,
releases and bug form are left out, so the few tests that read those files fail. Two workflows of the port's own check that nothing private is
committed and run the rebuild tool's tests.

**This repository contains no game.** No game code, pictures, sounds, shaders, saves, keys or firmware are in it, and none may be added: not in
a commit, an issue, a pull request or a release. You need your own copy of the game, your own keys and your own firmware. Everything that a build
makes holds the game's code or data: never share it. Please do not ask here for any of these.

You also need a console that runs homebrew. This project does not help with that part.

## What the port adds

- the game on the PS5 with Direct3D 11 through DXVK and the RADV driver, as one build for every screen: put out at 3840x2160 and 120 Hz, or
  at 60 Hz on a screen without 120 Hz
- a settings menu for the controller, kept between starts:
  - Resolution, the size the game draws at: 3840x2160 (the default), 2560x1440 or 1920x1080. A change takes effect after closing and starting the
    game again. The smaller sizes are scaled to 3840x2160 with FSR 1; the rows for upscaling and FSR sharpness apply only to them
  - frame generation (AMD FSR 3.1), for a screen with 120 Hz, at all three resolutions
  - anti-aliasing (Native AA, AMD FSR 3.1), for a screen with 120 Hz, only at 3840x2160
- DualSense controllers, with motion; controllers that go away and come back; the console's own keyboard
- shaders made ahead on the PC, and prepared at the first start and while a match loads

Online play is off in this port.

## Where the port's files are

| Folder | What |
|---|---|
| `runtime/ps5/` | the PS5's part of the runtime; frame generation and Native AA in `runtime/ps5/fg/`, changed files of DXVK in `runtime/ps5/dxvk/` |
| `runtime/ps4/`, `tools/ps4/` | the PS4 layer that the PS5's builds on |
| `tools/ps5/` | compiles the runtime for the PS5 |
| `tools/rebuild5/` | the rebuild tool: from your game files to the finished application folder |

Everything else is OpenSmash-Ultimate, with changes in the runtime's shared files.

## Build the port

The rebuild tool runs on Windows. It needs Git, Python 3.12 or later with a few modules, Microsoft's Build Tools, the PS5 toolchain that
[its README](tools/rebuild5/README.md) names (a public download), and about 100 GB of space. DXVK, AMD's FidelityFX SDK and vkd3d are
fetched and compiled by the tool. **The tool has not been run from start to end yet;** its stages were tried one by one, some only as dry runs, and
the fetching over the network not at all. [GAPS-build.md](tools/rebuild5/GAPS-build.md) says exactly what was tried.

    git clone <address of this repository>
    cd <folder>/tools/rebuild5
    copy rebuild5.toml.example rebuild5.toml

Fill in your own paths in `rebuild5.toml`. For the source, name this clone and the commit you have (`git rev-parse HEAD` prints it):

    port_source = '..\..'
    port_commit = '<the 40-digit id>'

Then:

    python -B rebuild5.py run --only s40
    python -B rebuild5.py run

The first line looks whether all tools are there and names what is missing. `run` can be stopped and started again. See [tools/rebuild5/README.md](tools/rebuild5/README.md).

Never commit `rebuild5.toml`: it has the places of your game and your keys. Git ignores it.

## How this port was written

The port's code, its build tooling and this documentation were written largely with the help of AI coding assistants, directed, tested and
reviewed on real hardware by the port's author. Bug reports are welcome.

## Credits and thanks

This port stands on other people's work. The licences and copyright lines are in
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md) and [NOTICE.md](NOTICE.md); this is the plain list of who made what.

- **OpenSmash-Ultimate**, and WindowSmash and ssbu-recomp before it: the recompiler, the runtime and the Direct3D 11 renderer that all of
  this is built on.
- **ShiroKlein**, the PS4 port ([iHaiDeeZ/SSBU](https://github.com/iHaiDeeZ/SSBU)): the console layer in `runtime/ps4/` that the PS5's
  part builds on, and the first FSR 1 pass in the renderer.
- **Mihawk** ([mihawk-99](https://github.com/mihawk-99)): RADV, Mesa's Vulkan driver, running on the PS5
  ([PS5_Mesa](https://github.com/mihawk-99/PS5_Mesa)); PS5_Vulkan, the platform layer and application template around it; the PS5 payload
  SDK, whose heap code is in `runtime/ps5/sdk-heap/`; and Longshot Oberon, whose controller layout `runtime/ps5/pad.c` follows. Without
  the driver there would be no picture.
- **Mesa and RADV's authors**: the driver itself.
- **DXVK** (Philip Rebohle, Joshua Ashton, Robin Kertels, Jeffrey Ellison and its contributors): Direct3D 11 on Vulkan.
- **The Wine project**, vkd3d: the shader compiler.
- **AMD**: FidelityFX Super Resolution 1.0 and 3.1.
- **OpenOrbis, shadPS4, ps5-ezremote-client, switchbrew and libnx**: what is publicly known about the consoles' interfaces.
- **Opus and libvpx**: the game's music and movies.

The port itself is by **Phoenix606**.

## Licence of the port

GNU General Public License, version 3 or (at your option) any later version: [LICENSE](LICENSE). Parts from other projects keep their own
licences: [NOTICE.md](NOTICE.md) and [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

Icon: (c) the port's author, all rights reserved.

This port is not affiliated with OpenSmash-Ultimate, Nintendo, Bandai Namco, Sora Ltd. or Sony. All names belong to their owners.

---

*From here on: the README of OpenSmash-Ultimate, unchanged.*

# OpenSmash-Ultimate

[![Discord](https://img.shields.io/badge/Discord-join-5865F2?logo=discord&logoColor=white)](https://discord.gg/pkgyYGf3YB)
[![License: GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-blue)](LICENSE)

**[Website: live players, rooms and leaderboard](https://denkishi.github.io/opensmash-site/) · [Discord](https://discord.gg/pkgyYGf3YB) · [Releases](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/releases) · [Installation guide](docs/INSTALL.md) · [Issues](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/issues)**

OpenSmash-Ultimate turns *Super Smash Bros. Ultimate* into a native PC program by static recompilation. It translates the game's ARM64 code into C once, ahead of time, compiles it, and links it with a runtime that stands in for the Nintendo Switch. The game's code and data come from a copy you dumped from your own console.

It is the merge of [WindowSmash](https://github.com/OpenSmash-Ultimate/WindowSmash) and [ssbu-recomp](https://github.com/OpenSmash-Ultimate/ssbu-recomp); new work, issues and pull requests go here.

## Online

Play online from the launcher or the game's own menus. The **[website](https://denkishi.github.io/opensmash-site/)** shows who is playing right now, the open rooms and arenas, and the GSP leaderboard, overall and per fighter.

- **A server near you.** Official lobby servers by region (EU, NA East and South America; **Auto** picks the one that answers soonest). They relay every match, so no player's internet address reaches another player, and they take signed-in players: sign in once in the launcher (Discord, or e-mail and password). Epic Online Services is still there for those who choose it (`eos` in `online_server.txt`).
- **Rollback netplay** for fights, with no router setup.
- **GSP ranked** matches and a public leaderboard. Sign in with Discord on the website to see your own GSP and rank and to choose whether your name is shown.
- **Discord Rich Presence** with Join: friends can see what you play and join your room.
- Details and troubleshooting: [Multiplayer guide](docs/MULTIPLAYER.md).

> [!IMPORTANT]
> **This repository does not contain the game.** It holds no game files, keys, firmware or saves, and never will. You need your own copy of the game, dumped from your own Switch.

## Install

1. Download **[OpenSmash.exe](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/releases/latest/download/OpenSmash.exe)** from the latest [release](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/releases) and run it. It does the rest.
2. Choose where OpenSmash goes (about 60 GB free; not the Desktop or Documents) and click **Download and set up**. It downloads the project from GitHub into that folder, makes the **OpenSmash-Launcher** and **OpenSmash-Ultimate** shortcuts (desktop and Start menu), and opens the launcher there.
3. In the installer window, check that it found your game files (game plus its 13.0.5 update), keys and optionally firmware; fix any folder with **Browse**. Click **Set up and build** and wait: 30 minutes to a few hours.
4. Press **Play** in the launcher, or use the **OpenSmash-Ultimate** shortcut (the game without the launcher).
5. To update, open **Settings -> Update** in the launcher. Mods are in the launcher's **Mods** view; online is in **Settings -> Online**.

The first start is faster than before.

You need your own copy of the game, version 13.0.5, dumped from your own Switch, and a 64-bit Windows 10 or 11 PC; AVX2 is recommended, SSE4.2 works too. Linux and macOS (Apple silicon) are experimental. The [installation guide](docs/INSTALL.md) explains each step; [docs/BUILDING.md](docs/BUILDING.md) is the step-by-step setup and building from source.

## What's in it

| Area | What you get | Where |
| :--- | :--- | :--- |
| The game | The whole game recompiled for x86-64: menus, every mode, DLC fighters and stages, movies (VP9), music. | here |
| Online | Official lobby servers by region (EU, NA East, South America) that relay every match, one account for all of them, rollback netplay, GSP ranked and a leaderboard on the website, Discord sign-in and Rich Presence, room codes (`XXXXX-XXXXX`) and LAN rooms. | [Online](#online) |
| Mods | The OpenSmash launcher and mod manager, Skyline plugins, ARCropolis mods, a switch for every mod in the game's settings and in the launcher; native mods written against `hook.h`. | [#62](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/pull/62), [#63](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/pull/63), [#67](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/pull/67) |
| New fighters | Fighters with a kind and files of their own (up to 16), all eight colours; fighters written as C++ source. | [#67](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/pull/67), [#68](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/pull/68) |
| Graphics | Vulkan by default (Direct3D 11 stays a choice in `display.ini` and the settings menu); Metal on macOS; shader prewarm and Prepare Shaders; a faster first start. | [#64](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/pull/64), [#26](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/pull/26) |
| Settings | Game language, master volume, controllers (dead zones, invert, ignore), GameCube adapters, keyboard keys, low-latency display mode, the album. | [#56](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/pull/56), [#57](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/pull/57), [#60](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/pull/60), [#3](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/pull/3) |
| Memory | Caps on the shader prewarm and on the copy kept for mod reloads; a memory line in the log. | [#66](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/pull/66) |

## Guides

| Guide | Read it to |
| :--- | :--- |
| [Installation guide](docs/INSTALL.md) | install, update, add mods and go online. |
| [Setup guide](docs/BUILDING.md) | do every setup step by hand, and build from source. |
| [Playing](docs/PLAYING.md) | change the controls or the window, and find saves, screenshots and problem reports. |
| [Multiplayer](docs/MULTIPLAYER.md) | play online, in a private room, or on a LAN. |
| [Mods and Skyline plugins](docs/SKYLINE.md) | install mods and plugins and turn them on or off. |
| [DLC and unlocks](docs/DLC-AND-UNLOCKS.md) | use your DLC; the complete save (everything unlocked, no unlock notices). |
| [The 13.0.5 update](docs/UPDATES.md) | see which copies of the game count as 13.0.5 and how the update is applied. |
| [Linux](docs/LINUX.md) · [macOS](docs/MACOS.md) | install, build and run the experimental versions. The OpenSmash Launcher (`opensmash-launcher.sh`, `OpenSmash Launcher.command`) does setup, updates, Play, settings and mods in a window, with a game pad too (Steam Deck Game Mode). |
| [How it works](docs/TECHNICAL.md) | understand the recompiler, the runtime and every tool. |

UI language: the launcher and external menu offer English, Simplified Chinese, Japanese, Korean, Spanish, French and German, with a shared **Interface language** setting. See [UI languages and translation guide](docs/LOCALIZATION.md) for adding a language or translating new UI text.

## `ssbu-recomp/`

[`ssbu-recomp/`](ssbu-recomp/) holds ssbu-recomp as it was imported, with its history, so `git log` and `git blame` still show who wrote what. Its parts move out of the folder as they are ported to the root runtime, and the folder goes when it is empty. Material taken from the game was removed from every commit of its history on import.

## Getting help

- **Questions and finding players:** the OpenSmash-Ultimate Discord, **[discord.gg/pkgyYGf3YB](https://discord.gg/pkgyYGf3YB)**.
- **Setup problems:** see [If something goes wrong](docs/BUILDING.md#if-something-goes-wrong) in the setup guide.
- **Bugs:** use the **Report a problem** button at the bottom of the launcher, or open the [bug form](https://github.com/OpenSmash-Ultimate/OpenSmash-Ultimate/issues/new?template=bug_report.yml). **`play.log` is required**: it is at `<OpenSmash folder>\build\play.log` (the button opens that folder with the file selected). Drag it into the form. After a crash, also add the `.txt` report from the `reports\` folder. The form also asks for your version, renderer, graphics card and driver, operating system, and the steps that cause the bug.
- **Security problems:** report them privately, as [SECURITY.md](SECURITY.md) explains. Don't open a public issue.

> [!WARNING]
> Never post game files, keys, saves or generated game code in issues or pull requests. Logs and reports can contain your folder names, player names and internet addresses, so read them before posting. A crash report's `.dmp` file holds part of the game's memory: share it only privately, with someone who asked for it.

## For developers

Read [CONTRIBUTING.md](CONTRIBUTING.md) first. Its three rules hold for every change: nothing derived from the game goes into the repository, clean sources only, and every claim is measured.

### Built with AI coding tools

Much of OpenSmash-Ultimate was written with AI coding assistants, directed and checked by its maintainers: reading the game's code in a disassembler, writing the runtime and the tools, running the game headless to prove each change with its own logs and counters, and reviewing pull requests. That lowers the bar to contribute: you don't need to know ARM64, Direct3D or the Switch's services before you start. Describe the problem, let an assistant read the code with you, and hold it to the same rules as anyone else: [CONTRIBUTING.md](CONTRIBUTING.md)'s three rules, a measurement for every claim, and a test that fails without the fix. Say in your pull request what you checked yourself.

OpenSmash's source-only tests use made-up data and need no game files. Run them from the repository root, in PowerShell or a Unix shell:

```
python -m pip install -r tests/requirements-dev.txt
python -m unittest discover -s tests -v
```

CI runs these workflows from [`.github/workflows/`](.github/workflows/):

| Workflow | Runs on | What it checks |
| :--- | :--- | :--- |
| OpenSmash tests | Windows, Linux, macOS | The unit tests. |
| Runtime compile | Windows, Linux, macOS | The whole runtime, with its platform layer, compiles and links into the game's program as a player's build makes it, on a made-up game (`tools/dev/runtime_compile_check.py`); on Windows and Linux for both instruction sets. Every runtime source is in the program unless the script lists it as left out on purpose, and none is in a subfolder no build looks in. |
| ssbu-recomp Linux runtime | Linux | ssbu-recomp's host runtime compiles; its synthetic differential test, platform self-test and compile-scheduler test pass; `setup.py --tools-only` finds every tool and library the build needs; its log collector leaves game files out of a report. Its installer script, `install_deps.sh`, is only checked for syntax: the workflow installs the packages itself. |
| ssbu-recomp macOS runtime | macOS (Apple silicon) | The same on macOS, where `install_mac.sh` does run. It also builds the glslang shim, checks that `setup.py` stops at the dump check when given an empty dump, and reports what MoltenVK offers on the runner. |
| No game data | Linux | No Switch files (`.nca`, `.nsp`, `.nsz`, `.xci`, `.nso`, `.nro`, `.arc`), no key files, and no file over 10 MB, in any commit. |

## License

OpenSmash-Ultimate is free software under the GNU General Public License, version 3 or (at your option) any later version: **GPL-3.0-or-later**. [`LICENSE`](LICENSE) holds the license text. Third-party parts keep their own licenses, listed in [NOTICE.md](NOTICE.md).

The license covers this project's own source. It gives no rights to Super Smash Bros. Ultimate, its files, or anything built from them.

Super Smash Bros. Ultimate and related names belong to their respective owners. OpenSmash-Ultimate is an independent project and is not affiliated with or endorsed by Nintendo.
