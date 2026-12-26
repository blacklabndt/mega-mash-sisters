# From the game files to the game's objects (s10 to s38): what is not automatic or not proven

None of these stages has run on the real game files yet. What was tested, and how, is at the end.

## What was done by hand in the recorded run, and what the tool does now

| By hand then | Now |
|---|---|
| The folder with the game files also had the update 13.0.2; the port's tool chose 13.0.5 | `work/game-files` has links to exactly the files of the toml |
| `main` compiled twice, first with the exact NaN checks, and the second result chosen at the link | s35 compiles it once, with `-DRT_EXACT_NAN=0`. `sdk`, `subsdk0` and the fighters keep the checks, as in the build that runs |
| The list of the fighters came from a roster file of the 13.0.2 line | It is the sorted list of the modules; that is the same list |
| Batches 1 and 19 of the shared code started one by one, 2 to 18 by a script | s38 makes all 19. The members of 1 and 19 are still fixed lists in `s38_sharing.py` (chosen by hand in the 13.0.2 line) |
| The sharing scripts had fixed paths | `sharing/share.py` is the same script with its folders as arguments; `sharing/compile_shared.py` has the old commands and levels |
| `CCC_OVERRIDE_OPTIONS` gave the objects the old line's paths, to compare them with that line | Plain options instead. No object has a path in it, so the results can still be compared byte for byte |
| Three optimisation levels came from the 13.0.2 line | `objects-levels.json` |

## Still open

1. **Three pinned levels.** `main/g0017`, `g0057` and `g0244` are at `-O0`, `-O1`, `-O0`. `g0057` compiles at `-O2` in 21 seconds and `g0244` in 293;
   whether the faster code changes anything in play was not tried. Changing them makes other objects than the recorded ones.
2. **NaN results in `main`.** Without the checks a NaN can have other bits than on the original processor. The builds that run have it so. A way to
   keep the checks would be to leave them out only in the files where they cost most; which files may lose them is not known.
3. **Firmware is required.** The 11 fonts come from it, and s60 expects 11. The port can use open fonts (`--no-firmware`), but no PS5 build ever
   did. To allow it: s10 and s20 would have to accept no firmware, and s60 no fonts.
4. **Other dumps of the base.** The recorded run had a base and an update as `.nsp`. A game card image (`.xci`), an `.nsz` or a repacked file goes
   through the same tool, but was not tried. s20 compares the program and all 98 fighter modules with the recorded checksums, so other code is found;
   the three data layers are compared by size only, and a difference there is a warning.
5. **No DLC packages.** The port then writes no `aoc.cfg`, and s60 leaves it out. That build was not made. The added fighters are in the update and
   are translated in every case; without the packages they stay locked.
6. **The keys** cannot be made by a tool. s10 says when they are missing or do not open the packages. It never shows what a key file or the port's
   tool says about them.
7. **The C has no recorded checksums**, only the number of files (1,578). Where an earlier result is on the same PC, `compare_inputs.py` compares
   everything. For other PCs the checksums could be added to `expected-inputs.json`; they would have to be renewed with every change of the translator.
8. **The port's source.** The recorded C was written by the commit "Add the PS4 and PS5 build tools and the roster test". Since then neither the
   translator nor the set of replaced and wrapped functions changed, so the present commit has to give the same C. That was read, not run.
9. **Memory.** A new compiler starts only when 2.4 GB are free (2 GB for the shared code), but one that grows later can still fail. Then the stage
   names the object, keeps the others, and has to be started again with fewer jobs.
10. **Folders with a space or other letters** in the path of the work folder were not tried.

11. **Two modules for Python.** Unpacking needs `pycryptodomex`, the runtime's stage needs `Pillow`. Either one Python has both, or `game_python` in the
    toml names one with `pycryptodomex`.
## If the game files change

The port's tool refuses to mix two dumps in one folder. s20 then says which folder (`dump` in the game tree) has to be deleted first; no stage deletes it.

## What was tested

- `check()` of all five stages on the finished folders of the recorded run, read only: s20 to s38 accept them (s10 has no record there).
- The level of all 1,578 objects as s35 decides it: the same as in the recorded run. For 529 files also the choice between C and C++: the same.
- s35 and s38 for real on 101 made-up modules with no game code in them: compile, up to date, a damaged object, a changed C file, 17 batches, repair.
- s10 on made-up packages: complete, cut off, one bit changed, not a package, a game card image, missing keys; and its answers to made-up scans: other
  game, other update, keys that do not fit, few DLC.
- The dry runs of s10, s20 and s30, compared by eye with the commands of the recorded run.
- Not tested: s10, s20 and s30 for real, and the unpacking step without Microsoft's compiler.
