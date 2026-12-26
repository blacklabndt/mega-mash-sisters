# The shader stages (s70 to s76) and the console guide (s80): what is not automatic or not proven

The console can make every shader itself, but then it stands still each time a new one is needed. These stages make them ahead on the PC.
All of it is made from the person's own game. None of it belongs in a release.

## The stages

Times are from one laptop with 18 threads, partly out of logs, partly out of the times of the files. "Estimated" means that no log has it.

| Stage | Reads | Writes | Time | Size |
|---|---|---|---|---|
| s70 | `tools/shaderaot.c` and the runtime's shader sources, `shaders/keys.c` | `aot.exe`, `aot-plain.exe`, `keys.exe` | under 1 minute | 2 MB |
| s71 | the game's data and the images of `main`, `sdk`, `subsdk0` | `programs.pack`: 30,473 programs | 47 s | 658 MB |
| s72 | `programs.pack` | `keys.txt`: the name of each program's shaders | under 1 minute | 16 MB |
| s73 | both | one file for each shader in `work/shaders/cache-<sources>` | about 95 minutes with 18 jobs (estimated from two partial runs); with 4 jobs 5 to 7 hours | 1.9 GB, up to 3 GB on the drive |
| s74 | the results of s73 | `coverage.json` | seconds | |
| s75 | the shader files | `console-data/shadercache-pacing.pak` | some minutes (estimated) | 1.9 GB |
| s76 | the pack, the game's data | `console-data/shadercache-scenes.bin` | 55 s | 1.4 MB |
| s80 | the finished folders | `INSTALL.md` | at once | |

s73 can be stopped at any time. It keeps every finished shader and goes on from there.

## Other numbers than the recorded pack

The pack that is in use has 68,362 shaders. This tool is expected to make about **68,012**. The 350 others did not come from the game files:

- 327 were taken out of the shader cache of the older 13.0.2 build. They depend on values that only the running game has.
- 23 were found in logs of the console.

The console makes them when they are first needed and keeps them. Two optional ways to have them in the pack, both with files from your own console:

- Copy the title's logs (`*.log`) to `work/shaders/console-logs` before s73. Names of shaders in them are made too.
- Copy `v1002_*.dxbc` out of the data folder's `dump/shadercache` to `work/shaders/console-cache` before s75. They are packed as they are.

Six shaders with jump tables are left out on purpose (the PC's tool cannot make them); the console makes them. One program is not readable as a
shader and six are not valid; that is the same in the recorded run.

## Still open

1. **Not run for real as a whole.** See "What was tested".
2. **Python packages.** s71 and s76 read the game's data with the port's `nca.py`, which needs `pycryptodomex`, and `zstandard` with a Python older than
   3.14. The stages use `game_python` of the toml, or else `python`. If the package is missing, they say so and how to install it. A release that
   brings its own Python should have both.
3. **Microsoft's compiler for the PC tools.** s70 compiles for Windows with the `clang.exe` of `deps`, but it needs Microsoft's headers and libraries.
   It finds them by itself (`vswhere`), or through `vcvars` in the toml. The other stages can do without Build Tools, these cannot. A release could
   bring the three programs ready made.
4. **`d3dcompiler_47.dll` of Windows** makes the final shader code. The programs use the one of the system, so another version of Windows can give
   shaders with other bytes. They work the same, but a comparison by checksum with another PC is not possible.
5. **The form of the scene list has to fit the port's source.** This tool writes form 2, which also names what the first start prepares. s76 reads the
   form out of the source and stops if it is another one. When the tool was written, the source with form 2 was not committed yet; `port_commit` has to name a commit that has it.
6. **`aot-plain.exe`** is the same program with three changes for the PS5 switched off. The runtime asks for some shaders under both rules. If the
   runtime's rules change, `DECIDING` in `shader_common.py` has to name the new source files too.
7. **A changed shader source makes everything again,** in a new folder `cache-<sources>`. The old folder stays; delete it by hand to get 2 to 3 GB back.
8. **Shader stages do not depend on the variant.** The same two files serve 1080 and 4k120.

## What was tested

- The names that s73 asks for, with the recorded logs added: the same 68,041 as in the recorded run, one by one.
- s70 for real. s72 to s75 for real with two made-up shader programs; stopped and continued; a damaged file and a cut pack are found.
- s71's collector and s76's list on a made-up archive; s76 gives the same bytes there as the script of the recorded run.
- s80 for real on a made-up application folder.
- Not tested: s71 to s76 on the real game with this tool, and s73 with 68,000 shaders.

## To prove it

    python -B rebuild5.py --config <toml> run --from s70 --to s72      about 3 minutes, 0.7 GB
    python -B rebuild5.py --config <toml> run --only s73               about 95 minutes with jobs = 18, up to 3 GB; it can be stopped and started again
    python -B rebuild5.py --config <toml> run --from s74 --to s80      about 10 minutes, 2 GB

Then compare the pack with the recorded one: every name of the new pack should be in the old one, with the same bytes on the same PC.
