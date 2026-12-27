# Desktop Snow — *New Year is already here.*

A New Year / Christmas overlay for **Windows 10 (2004+) and Windows 11**. Snow
falls over the whole desktop and **settles on the top edge of every window and
the taskbar**, follows windows while you drag them, and flies off when you fling
a window. Grow Christmas trees, build snowmen that ride on your windows, and
get visits from Santa, a gift train and a snowman-hunting yeti.

Native C++20 / Win32 / Direct3D 11 / DirectComposition / Direct2D. One
self-contained exe, no runtime dependencies.

## Download

[**Latest release**](../../releases/latest):

- **DesktopSnow-Setup-<version>.exe**: recommended for everyday use. Installs per user without administrator rights.
- **DesktopSnow-<version>-win64.zip**: extract the entire folder and run `DesktopSnow.exe`. Keep the included launchers beside it so the app runs in portable mode and saves its settings in the folder.

Works on Windows 10 (2004+) and Windows 11, x64.

[What is new in 1.4.0](docs/RELEASE-1.4.0.md).

If the updater in 1.3.0 or earlier rejects the ZIP, quit Desktop Snow and update once by hand: run Setup for an installed copy, or back up your portable settings and extract the new ZIP over the old portable folder.

## Install & run

For testing, CI also publishes a package with the Windows test harness.
Open the PR's or branch's latest *windows* run (Actions tab)
and download the artifact `DesktopSnow-win64-<commit>`. It contains
`DesktopSnow.exe`, `SnowHarness.exe`, the double-click launchers `START.cmd`
and `TEST.cmd` (wrappers around `run.cmd` and `harness.cmd`, also included) and a
`README.txt` with the exact steps. The exes link the C++ runtime statically
(`/MT`), so they run on a clean Windows without a Visual C++ redistributable.
CI checks the exes' imported DLLs on every run.

1. Run the installer, extract the portable ZIP, or build from source below.
2. Run `DesktopSnow.exe`. A snowflake appears in the tray (it may be in the
   `^` overflow; drag it onto the taskbar to keep it visible).
3. Everything is in the tray menu: on/off, intensity, effect, theme, quick
   settings, *Decorate…*, *Surprise me*, language, launch at startup, quit.

| Hotkey | Action |
|---|---|
| `Ctrl+Alt+S` | snow on/off |
| `Ctrl+Alt+D` | decorate mode (trees, ornaments, snowmen); `Esc` / right-click to leave |

Installed and standalone copies keep their state in `%LOCALAPPDATA%\DesktopSnow\state.json`.
Portable copies keep `state.json` and `logs\` beside the executable.
State is versioned and saved atomically, with `state.json.bak` as the last good copy.
Older roaming state and compatible Electron settings are imported on first run.

## Build (Windows)

Requirements: Visual Studio 2019/2022/2026 or the free *Build Tools* with the
**Desktop development with C++** workload (CMake comes with it):

```
winget install Microsoft.VisualStudio.2022.BuildTools --override "--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive"
```

| Command | Result |
|---|---|
| `build.cmd` | Release build + unit tests → `dist\DesktopSnow.exe`, `dist\SnowHarness.exe` |
| `build.cmd -Config Debug` | Debug build → `dist-debug\` |
| `run.cmd` | Debug build and run with the debug overlay, a log console and telemetry (`dist-debug\telemetry.csv`); separate "dev" instance |
| `harness.cmd` | drag-sync measurement (see below) |

From Linux/macOS you can only compile-check:
`cmake -S . -B build/mingw -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake && cmake --build build/mingw`
and run the portable unit tests: `cmake -S . -B build/host && cmake --build build/host && build/host/bin/snow_tests`.

CI (`.github/workflows/windows.yml`) builds the PR head commit with MSVC on
`windows-latest` and runs the unit tests. It checks that the exes import no
Visual C++ runtime DLLs and uploads the ready-to-run zip. Then it unzips that
zip into a fresh folder and runs the packaged `START.cmd` and `TEST.cmd` (which
call `run.cmd` and `harness.cmd`) from there. The packaged scripts live in
`packaging/`.

## How the window tracking works

- Desktop Snow reads the visible window frame in physical pixels with
  `DWMWA_EXTENDED_FRAME_BOUNDS`. The app uses per-monitor DPI awareness.
- Each window with accumulated snow, a resting snowball, or a snowman gets a
  small transparent DirectComposition canvas immediately above it in the same
  z-order band. Higher windows cover it in the normal desktop composition.
- The WinEvent thread moves the canvas as soon as a location-change event
  arrives. A move reuses the existing pixels. The renderer updates the canvas
  when the snow changes, the window resizes, or its DPI changes.
- The monitor overlay draws falling flakes, guests, taskbar snow, airborne
  objects, and desktop decorations. It clips them against the measured window
  bodies. The canvas passes ordinary Windows input through. The snowball mouse
  hook handles presses on visible window snow.
- Both layers hide for fullscreen pause and resume with transparent backgrounds.
  See [Tracking, rendering, and limits](docs/SYNC.md#event-driven-window-canvases).

- **Fullscreen pause** (tray: *Pause during fullscreen*, on by default): per
  monitor, the first relevant window in z-order is fullscreen when its DWM frame
  bounds cover the monitor (a captioned maximised window is not; always-on-top
  and floating windows such as picture-in-picture or player controls are looked
  through; Alt+Tab, Start, taskbars and click-through overlays are ignored).
  `SHQueryUserNotificationState` adds exclusive D3D and presentation mode.
  Checked on WinEvents (foreground, foreground moved/resized, windows shown,
  hidden, closed) plus a 500 ms fallback timer, debounced 300 ms. That monitor's
  overlay is hidden, spawns no snow and its flakes freeze; with every monitor
  paused the renderer sleeps. The snow fades back in over 0.6 s.
- **Taskbar snow** (tray: *Snow on the taskbar*) is drawn at desktop level: any
  window in front, e.g. a maximised app's status bar, covers it.

## Measuring sync (`harness.cmd`)

`SnowHarness.exe` starts the overlay in measurement mode, puts a black backdrop
and a blue test window on the primary monitor, moves the window with
`SetWindowPos` along sweeps (still, slow, fast, sine, sudden stop, vertical) at
60/144/1000 Hz input rates, captures every composed frame with Desktop
Duplication (GDI fallback) and measures, in pixels, where the overlay's outline
is versus the real window edge. It also checks the visible frame against
`GetWindowRect` vs `EXTENDED_FRAME_BOUNDS` and that clicks pass through.
The outline rides in the same kind of canvas used for window snow. The
default sweep uses late frame pacing. The harness then runs plain snowfall
for three minutes (`--snowfall <sec>`, 0 skips it) and logs the frame rate.
It writes the report to `SnowHarness-results.txt` and the raw captures and CSV
files to `harness-results\<time>`.

`SnowHarness --integration` checks live drift pixels and bounds, canvas
translation and z-order, caption click-through, occlusion, and transparency
after fullscreen recovery. It also checks idle and resize FPS, frame time, and
that resizing a real window sheds snow.

`SnowHarness` also runs a **fake fullscreen app** test: a borderless window
covers the test monitor; the overlay must hide, present nothing, drop its CPU
use and come back with snow after the window closes. CI fails if it doesn't.
CI also renders every decoration with Direct2D into PNGs (artifact
`decor-render-<commit>`, `DesktopSnow.exe --render-decor <dir>`).

## Project layout

```
src/core/      portable: pile model, motion/scatter, world, visitors, settings, JSON, themes, strings
src/app/       Windows: tracker, render engine, tray/app, Direct2D artwork, platform helpers
src/harness/   SnowHarness.exe (drag-sync measurements)
tests/         unit tests (pile, scatter, prediction, settings persistence, world, harness detection)
docs/          AUDIT.md, SYNC.md, TEST-CHECKLIST.md
assets/        optional PNG overrides (see assets/README.md)
reference/macos-electron/   the original Electron app, frozen for macOS comparison
```

Effects are pluggable through the simulation settings (`effect`: `snow`,
`confetti`, `none`); snow is the flagship.

## Known limitations

- A window and its snow canvas can move in different composed frames due to
  WinEvent delivery and DWM scheduling. [Tracking limits](docs/SYNC.md#event-driven-window-canvases)
- Rounded-corner radius is inferred (Windows does not report the actual radius);
  override with `piles.cornerRadius` in `state.json` if a theme/app differs.
- Exclusive-fullscreen games, the UAC secure desktop and the lock screen are never
  drawn over (by design). Windows on top of the overlay (other always-on-top apps,
  Start menu) hide the snow under them.
- The `Assets` folder mentioned in the brief is not in the repository yet; all
  artwork is procedural until it is added (assets/README.md).
- macOS is not a target; the original Electron app remains in `reference/`.
