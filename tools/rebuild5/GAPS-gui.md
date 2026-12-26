# What the window needs from the driver

Written for the author of `rebuild5.py`. The window (`gui`) only starts `rebuild5.py` and reads what it prints.
The window reads these forms; what the driver does differently at the end is listed at the bottom.

## Commands

| Call | What the window expects |
|---|---|
| `rebuild5.py --config FILE list` | one line per stage in order: the stage's module name first (`s10_inputs`), then white space, then any text. Needs no valid paths. |
| `rebuild5.py --config FILE run [--from STAGE] [--to STAGE] [--dry-run]` | runs the stages in order, both ends included |
| `rebuild5.py --config FILE check` | calls every stage's `check(cfg)`, changes nothing |

`--config` names a complete toml file. The window never changes `rebuild5.toml`; it passes a copy with the person's changes.

## Lines while running (one per event, flushed at once)

    == s70_shader_programs: running
    == s70_shader_programs: done, 63 s
    == s70_shader_programs: up to date
    == s70_shader_programs: would run
    == s70_shader_programs: failed: one line that says why

Every other line belongs to the stage that is running. Exit code 0: everything done. Any other: something failed.

## Lines of `check`

    -- s70_shader_programs
    ok    results are there and valid
    FAIL  the text of one problem

and at the end `N failures, N warnings, N ok`.

## How the driver does it now

Everything above is there. It also prints, and the window reads:

- lines of a stage with three spaces in front, `   why: ...` as the first of them, and `   progress N of M (P %)` for a bar inside the stage. A stage without such lines is
  estimated from `gui/times.json`;
- `warn  text` in `check`;
- `FAIL  text` and exit code 2 when the settings themselves are wrong.

The window reads two files of the driver, and changes neither: `work/state/<stage>.json` (`started`, `finished`, `seconds`) and `output/staged.json` of s60.

## Still open

1. The settings `vcvars`, `clang_cl`, `game_python` (paths) and `verify_inputs` (switch) are in `KEYS` of `common.py` now. The same rows in `MORE` of
   `gui/settings.py` have no effect any more and can go.
2. `THIRD-PARTY-NOTICES.md` and a folder `LICENSES` beside `rebuild5.py` do not exist yet. The Credits screen has buttons for both and says that they are missing.
   The list on that screen (`gui-web/src/credits.json`) was made by hand and has to be compared with them; `s40` has the list of the tools.
3. `gui/times.json` has the times and sizes of one laptop. Those for s46 (with a network) and s73 are estimates, and all others should be renewed after the first full run.
4. Closing the window with a running build was tested with the stand-in only, not with the real tool.
5. The window has the name and banner of the older tool. Whether they stay is the owner's choice.
