# A window for the rebuild tool

Double-click `Rebuild Tool.cmd`. It runs `rebuild5.py` in the folder above; that tool does all the work. It needs Python 3.12 or later with
`pywebview` and Microsoft WebView2, which Windows 11 has. If one of those two is missing, the same screens open in your browser instead.

| Screen | What it does |
|---|---|
| Setup | All settings of `rebuild5.toml`: your game files, the folders, the programs and the package. Shows for each place whether it is there. |
| Check | Asks every stage whether its results are there and valid. Changes nothing. |
| Build | Choose the work folder, and all stages or a part. Shows each stage, the time so far, about how much is left, and the log. A dry run only shows what would be done. |
| Result | What was made, how large it is, and the buttons to open the output folder and `INSTALL.md`. |
| Credits | Whose work the tool uses, and the licences. |

**Time left** is an estimate from `times.json`, which has the times of one laptop. Yours can differ a lot.

**Stop** ends the build that this window started and everything that build started, nothing else. Finished stages are kept.

**Closing the window** during a build asks what to do. If you leave the build running, open the window again to follow it.

Keys: Ctrl+1 to Ctrl+5 for the screens, Ctrl+Enter for the main button, Ctrl+. for stop.

If the computer goes to sleep, the build waits too. Do not edit files in the work or output folder: many of them are the same file under two names.

## What it never does

- It does not contact the console or any network, and uploads nothing. The window talks to its own small server on this computer (127.0.0.1),
  which answers only that window. The tool itself fetches public sources: the libraries
  (stage s46), and the port's own source if you give it an address.
- It does not open your key files. It only shows the folder they are in.
- It does not copy keys or game files.
- It does not change `rebuild5.toml`. Your changes are kept in `gui\data`, and the tool gets a complete copy of the settings with them.

## For developers

`app.py` the window, `server.py` its server, `core.py` what the screens can do, `child.py` starting, following and stopping the tool, `parsers.py`
reading its output, `settings.py` the settings, `dialog.py` the folder dialog for the browser. Which lines the window reads is in `..\GAPS-gui.md`.
The pages are in `..\gui-web`. After a change there, run `npm ci` and `npm run build` in that folder; using the window needs no Node.

`data` has what the window remembers and the output of each run. It is not part of a release. It may be deleted when no build is running, which
also forgets changed settings.

    python -B -m unittest discover -s gui\tests       a stand-in for the tool, builds nothing
    python -B gui\app.py --selftest                   the real window and tool: every screen and a check
    python -B gui\app.py --selftest build             the real window: start, stop and close with the stand-in
