# Turrican Switch

Native Windows port of the Nintendo Switch Turrican games, made by static recompilation (AArch64 to C, built on
[LAS Recomp](https://github.com/peiikai/LASRecomp)) with a host runtime of its own (kernel, services, NVN on Vulkan or
OpenGL, audio, input):

- Turrican Flashback (both Switch releases),
- Turrican Anthology Vol. I,
- Turrican Anthology Vol. II.

**No game files are included.** You need your own extracted `exefs/` and `romfs/` of each game you own.

## Status

- All three games run at 60 fps: menus, the emulated Turrican games, saves, audio, controllers (the button icons
  follow the controller type: Switch, Xbox or PlayStation).
- Launcher (Hungarian, Tkinter): game picker, window size and full screen resolution, renderer, keys, log, and
  "unlock all extras" for the Anthology games (achievements, Gallery, Bonus Jukebox).
- Not done: the Anthology intro video (the Switch's hardware VP9 decoder is not emulated, the step is skipped).
- Work in progress; see [docs/NOTES.md](docs/NOTES.md) for the findings.

## Build and run (MSYS2 CLANG64)

```bash
export PATH="/c/msys64/clang64/bin:/c/msys64/usr/bin:$PATH"
sh tools/build_game.sh <game folder>      # recompiles that game's code (once per game; add `v2` for older CPUs)
make -j                                    # the runtime (turrican.exe)
tools/run_test.sh 30   # runs with a scratch data folder (work/run) and shows the log
```

Screenshots of a test run: `LARECOMP_SHOT_AT=400,900 tools/run_test.sh 25` (into `work/run/build/frames/`).

Play: `run_turrican.bat`, or the launcher from source (`pythonw launcher/turrican_launcher.pyw`). For another PC (no
MSYS2 or Python there): `tools/package.sh` makes `dist/Turrican Collection`: copy your own `exefs\` and `romfs\` into
`game\Flashback`, `game\Anthology_I`, `game\Anthology_II` (or choose their folders in the launcher) and start
`Turrican Collection.exe`. The launcher (Hungarian,
Tkinter, built with PyInstaller) checks the game files against the build the port was made from, sets the window /
full screen, renderer, 60 Hz switch, software GPU, frame counter, volume and keyboard keys (`user\larecomp.ini`), and
shows the game's log (`user\last_run.log`). `bin\turrican.exe` is a GUI program there (no console window).

Renderer: Vulkan by default; without a Vulkan 1.3 GPU the game uses OpenGL 3.3 by itself. To choose, put
`renderer = opengl` (or `vulkan`, `auto`) in the settings file, or set `LARECOMP_RENDERER=opengl`.

Older PCs: CPUs without AVX2 load `turgame_v2.dll` (built by `make` too), and without a Vulkan 1.3 GPU the game runs
on Mesa's lavapipe (Vulkan on the CPU, shipped by `tools/package.sh`) at half resolution. See
[docs/NOTES.md](docs/NOTES.md#older-pcs).

Findings and the plan: [docs/NOTES.md](docs/NOTES.md).

## Tools

Python 3.12 venv in `tools/venv` (`lz4`, `capstone`, `unicorn`). Compiler: MSYS2 CLANG64.

```bash
tools/venv/Scripts/python.exe -I tools/nso_extract.py exefs work/nso
tools/venv/Scripts/python.exe -I tools/nso_symbols.py work/nso
```

## Credits

- [LAS Recomp](https://github.com/peiikai/LASRecomp) (MIT): static recompiler and host runtime this builds on.
- [Super Odyssey PC Recomp](https://github.com/Simon3Sarkis/super-odyssey-pc-recomp) and
  [UltraTears](https://github.com/kuraeow/ultratears): reference for the approach.
