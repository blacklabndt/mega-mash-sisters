# What is still missing or done by hand: driver, runtime, link, application folder

For whoever finishes the tool. "Old tree" is the folder of the 13.0.2 port, `base_tree` in the toml.
Nothing below was run for real by this part's author. What was checked is at the end.

## Before a release

1. **The port's source is not public.** It is a local branch, `ps5-merge`, that was never pushed. Needed: publish that tree with its history or as one
   commit in a public repository, with `LICENSE` and `NOTICE.md`; look through it for private paths, addresses and names first (the notes of the port say that this
   search has not been done on all files); put its address in `port_url` and the 40-digit id in `port_commit` of `rebuild5.toml.example`. s45 then runs
   `git fetch --depth 1 <port_url> <port_commit>`, which GitHub allows. The other way is to carry a git repository in the release and name it in `port_source`.
2. **Sources that are not in the port's tree yet**, see the table below: `dxvk_adapter.cpp`, `dxvk_image.cpp`, `presentation-probe.cpp`, the shader cache
   writer, `radv_loader.cpp`, and DXVK's PS5 changes themselves (`rebuild/patches/dxvk-*` of the old tree). Put the first three in `runtime/ps5/dxvk/` of the
   port: s52 looks there first.
3. **`base_tree` is the whole old tree.** The tool uses only these parts of it: `dxvk`, `dxvk-build`, `shader-compiler`, `media-libs`, `SSBU/tests/ps5-render`,
   `probe-async-aa`, `size-review/pacing/scan-test/presentation-probe.cpp`, and from `size-review/pacing/fsr31/native-aa` the files `amd-combined.o` and
   `hitch54_dxvk.py`. With `libraries = 'build'` also what `rebuild/worktree.py` lists in `LIBRARY_COPY` and `LIBRARY_FLAT`. A release needs a folder with just these.
4. **Title id, name and picture** are the test values (`PPSA99289`, "OpenSmash 13.0.5 boot test", OpenSmash's own logo). They have to be chosen.
   The data folder `/data/SSBU-OS5` was called a placeholder in the first notes and decided later; it is compiled into the program.

## Defect that is mended, not tried in a real run

With `libraries = 'build'` stage s40 failed the first time: it looked for files in the folder that s47 had not made yet. `expected()` in s40 now leaves out what
s47 makes, and looks for what s47 copies in `base_tree`. Tested with made-up paths only. `libraries = 'ready'` was never affected.

## Objects that the hand-made link takes from the old tree

| Object | Used in | What it is | Source and command | Now in this tool |
|---|---|---|---|---|
| `radv_loader.o` | both | connects DXVK with RADV | `SSBU/tests/ps5-render/radv_loader.cpp` (MIT); one clang command, in `rebuild/libraries.py`, gave the same bytes | compiled by s52 |
| `probe-dxvk/spirv_mapping.o`, `util_log.o` | both | two base classes of dxbc-spirv with type information | `dxvk/subprojects/dxbc-spirv/spirv/spirv_mapping.cpp`, `util/util_log.cpp`; command in `probe-dxvk/build.py` | compiled by s52 |
| `hitch54-util_file`, `hitch54-dxvk_shader_cache` | both | DXVK's shader cache written off the frame threads | made by `native-aa/hitch54_dxvk.py`, `compile_objects`, from DXVK's own files | s52 calls that script as the hand-made link does. Its text could not be read, see below. Better: put the two finished .cpp files in `runtime/ps5/dxvk/` and compile them like the next rows |
| `interop37.o`, `cs37.o`, `queue40.o` | 4k120 | `d3d11_interop.cpp`, `dxvk_cs.cpp`, `dxvk_queue.cpp` with the submission clock, the wrapped video calls and the queue order | finished .cpp files are in the port's `runtime/ps5/fg/bridge` and are the same as the old tree's but for line ends; DXVK's own command from `compile_commands.json` | compiled by s52 from the port's source |
| `probe-async-aa/dxvk_adapter.o`, `dxvk_image.o` | 4k120 | second compute queue | `probe-async-aa/queues.py` changes DXVK's files and compiles them; the changed .cpp files lie beside it | compiled by s52 from those .cpp files (borrowed) |
| `scan-test/presentation-probe.o` | 4k120 | picks the 119.88 Hz mode, 3840x2160 | `size-review/pacing/presentation-probe.py` with `TEST_NATIVE_4K=1` and `TEST_FSR31_COMBINED=1`; the changed .cpp lies in `scan-test` | compiled by s52 from that .cpp (borrowed). The old tree writes this file again with every build of its own, with other values if other switches are set: a release has to carry a copy |
| `native-aa/amd-combined.o` | 4k120 | FSR 3.1: upscaler, optical flow, frame generation | AMD's SDK 1.1.4 (MIT) plus `aa.cpp`, `amd-platform.h`: `compile-shaders.py`, `compile-aa-shaders.py`, `rebuild/fsr_order.py --apply`, `compile-amd.py`, `compile-aa.py` | copied when `libraries = 'ready'`; made by s47 when `'build'`. The result has the same shaders in another order and has never been started on a console |
| 9 DXVK archives in `dxvk-build` | both | DXVK for the PS5 | `configure.ps1`, `build-libs.ps1` (Meson, Ninja, glslang) | linked from the old tree, or made by s47. Four are thin archives, so the whole folder is needed |
| `media-libs/libopus.a`, `libvpx.a` | both | codecs | `build-media.py`; sources in `third_party` | the same |
| `shader-compiler/libvkd3d-shader.a` | both | HLSL compiler | `shader-compiler/build.py` (win_flex, win_bison) | the same |

Ready-made pieces of the toolchain that nobody makes here: RADV (`libvulkan_radeon.ps5.a`, the source is not on the PC) and `libc.prx` (its generator is in
`PS5_Vulkan/tooling/native`; an earlier try to run it was not finished). s40 compares both with their published hashes.

## Fixed places and other hand work

| What | Where | To automate |
|---|---|---|
| `deps` and AMD's SDK must lie beside `base_tree`, under fixed names, for `libraries = 'build'` | `ps5-cross.ini`, `shader-compiler/build.py`, `compile-*.py` of the old tree | give these scripts the paths as arguments. s47 checks the places and stops with a clear message |
| `C:/Program Files/Git/usr/bin/touch.exe` | `ps5-cross.ini` | any program that sets a file's time; a small Python script would do |
| the compiler's path is written in `dxvk-build/compile_commands.json` | made by Meson | s52 replaces the compiler by the one of the toml, but the SDK's include folders stay those of the PC that made the file. On another PC with `libraries = 'ready'` they have to be replaced too |
| the shared fighter code's check had the object folder fixed | the hand-made `checked_inputs.py` | done: s55 has its own version that takes the folder from the toml |
| two folders of objects for `main` (with and without exact NaN checks), chosen with `--nonan` | the hand-made link | the stage that compiles the game's code has to compile `main` with `-DRT_EXACT_NAN=0`. If it uses another folder, `main_objects` names it |
| a junction `dump/nro` into the port's tree | made by hand | s50 makes links when the game was unpacked elsewhere |
| the runtime was compiled only when somebody thought of it | the hand-made link does not compare times | s50 runs again when a file of the runtime is newer |
| the font Consolas Bold is read from Windows | `tools/linux/make_overlay_font.py` | without it the script uses its own way; not tried here |
| `param.json` came from a script of the Vulkan template, with the day of the build in it | the hand-made stage script | done: s60 has the function (MIT, notice kept), with the day of the source's commit |
| the shader pack is copied to the console apart from the title | the hand-made deploy script | outside this part; see `INSTALL.md` of stage s80 |

## Differences from the hand-made build

- The limit is 1,108,651,946 bytes to load, less than that is needed. The hand-made link allowed 1,468,006,400.
- `--autotest` and `--ring` do not exist here. s55 also refuses a program that has the test build's text in it, or the names of another build's folders.
- The day in `param.json` is that of the source, and `4k120` differs from `1080` only in `attribute3`.
- The runtime files are compiled several at a time.
- The single objects are compiled from source each time; the hand-made link copied most of them.

## Package

- `rebuild/package/package.py` of the old tree is used unchanged. It has never made a package that was installed on a console.
- Its folder has a file with published debug values. Whether a release carries it is the owner's decision; s65 only passes the paths on and never opens it.
- `package.py` never writes over a package. s65 uses one folder for each program and stops when a package is there.
- The shader pack is not in the package.

## What was checked, and how

- All files compile (`py_compile`); `list`, `check` and `status` run through all stages with a test configuration.
- Dry runs: s40, s45, s47, s50, s52, s55, s60 and s65 were each run alone with `--dry-run`; s70 to s76 passed in one earlier dry run. A dry run of everything
  stops at s10 without the paths of the game.
- s55's list of game objects, with the shared code, and its whole linker line are the same as those of the hand-made link, for both variants. For `1080`
  the runtime part is the same too. For `4k120` the only differences in the runtime part are `autotest.o` and the recompiled `hle_fight_test` and
  `hle_input_seq`: the hand-made folder held a hands-free test build at that time, and s55's check of the finished program refused it, as it should. The single
  objects after the runtime were compared by name and order only, not by content.
- Not run: s40's hashes, unpacking the source (s45), every compiler and linker call, signing, packaging. `s47`'s script was run for the old line only.

## Refused on the PC

1. Reading `native-aa/hitch54_dxvk.py`. Not read. It is only known by what the hand-made link does with it and by the names of the files it makes.
   s52 runs this script all the same: somebody has to read it before a release.
2. An edit of `parts.py` (the defect above). The refusal applied only to the edit. The defect was mended later, in s40.
