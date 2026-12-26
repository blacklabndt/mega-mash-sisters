# What is still missing or done by hand: libraries, runtime, link, application folder

For whoever finishes the tool. What was run and what was not is at the end.

## Before a release

1. **Nothing was fetched from the network yet.** s46 was run with local copies (`dxvk`, `fsr_sdk`, `downloads`). The addresses in `parts.py` were not opened by it. Those of DXVK, its
   submodules, the FidelityFX SDK, vkd3d and SPIRV-Headers are the ones that the copies came from. The addresses of the win_flex and glslang archives follow the naming of
   those projects' releases and still have to be tried. A wrong file cannot get in: every archive has its SHA-256, every checkout its commit id.
2. **`deps` is a folder of another project's release.** The tool does not fetch it. `README.md` has its parts, revisions and hashes. s40 was only tried with that release,
   not with a folder that somebody put together from the single projects.
3. **`port_commit`** has to be the 40-digit id of a commit of the port's public source that has `runtime/ps5/dxvk` and `runtime/ps5/fg/fsr`.
4. **The program from these libraries has not been started on a console.** All objects that are linked are the same as those of the tested program, apart from texts with
   places of the build (see "What was checked"), but nobody has tried it.
5. **Title id, name and picture** are the test values. They have to be chosen.

## Where each outside piece comes from now

| Piece | Now |
|---|---|
| DXVK for the PS5 | s46 fetches v3.1.1 and applies `patches/dxvk-3.1.1.patch` and `patches/libdisplay-info.patch`; s47 compiles it |
| `dxvk_adapter`, `dxvk_image`, `presentation-probe`, `util_file`, `dxvk_shader_cache` | changed DXVK files in `runtime/ps5/dxvk` of the port, compiled by s52 with DXVK's own commands |
| `interop37`, `cs37`, `queue40` | the same, in `runtime/ps5/fg/bridge` |
| `radv_loader` | the port's own file in `runtime/ps5/dxvk` |
| `spirv_mapping`, `util_log` | DXVK's own files, compiled once more with type information |
| FSR 3.1 (`amd-combined.o`) | s46 fetches AMD's SDK; `fsr_build.py` applies `patches/fidelityfx-1.1.4.patch` and compiles it with `runtime/ps5/fg/fsr` |
| vkd3d | s46 fetches 2.1; s47 compiles it, unchanged |
| Opus, libvpx | in the port's `third_party`; s47 compiles them |
| compiler, PS5 SDK, start code, `ps5-native-tool`, `libc.prx`, RADV | the folder `deps`, which the person gets, see `README.md` |
| Microsoft's Build Tools | the person installs them; only for the shader programs (s70) |
| package maker (`package_tool`) | not published with this tool. Only `package = true` needs it; the folder works without it |

The patches of AMD's SDK keep the lines that write "AMD init" to the log. They are in the tested object, so they were left as they are.

## Fixed places and other hand work

| What | Where | To automate |
|---|---|---|
| two folders of objects for `main` (with and without exact NaN checks) | earlier builds | `main` has to be compiled with `-DRT_EXACT_NAN=0`. If it is in another folder, `main_objects` names it |
| the font Consolas Bold is read from Windows | `tools/linux/make_overlay_font.py` | without it the script uses its own way; not tried here |
| the shader pack is copied to the console apart from the title | by hand | see `INSTALL.md` of stage s80 |

## Package

- The package maker has never made a package that was installed on a console.
- Its folder has a file with values for signing. s65 only passes the paths on and never opens it.
- It never writes over a package. s65 uses one folder for each program and stops when a package is there.
- The shader pack is not in the package.

## What was checked, and how

This was before the resolution setting, the batched writes of the shader caches and the four swap chain images came in. The source and the link step (s55:
one more define, ten more wrapped functions) changed for them, and the tool has not been run again since. The numbers below are of the older program.

Run for real, with a tree of the port's public files, `deps`, and local copies of what s46 fetches:

- s40, s46, s47, s50, s52 and s55. The game's objects and the shared fighter code were those of an earlier build, only read.
- The patched DXVK is the same tree as the one of the tested build. Of its objects, and of those of vkd3d and libvpx, only texts with source places differ.
  Opus and the whole FSR object are the same to the byte.
- Of the 2,061 objects that are linked directly, 2,058 are the same to the byte as in the tested build. The other three differ in the name or place of their source file.
- The program needs 1,095,672,834 bytes to load, 12,979,112 under the limit.

Not run: s45 with this source, everything over the network, s60 with this program, and the stages for the game's code and the shaders after this change.
