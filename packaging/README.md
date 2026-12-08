# Desktop Snow

Snow falls over your desktop: drifts grow on the taskbar and window edges, snowballs can be
thrown, stacks of them turn into snowmen, and a hard landing scatters a snowman back into
three balls and flying clothes.

## Two ways to run

* **This folder is the portable edition.** `DesktopSnow.exe` runs right here, and every file
  it writes (settings, logs) stays in this folder, so the whole directory can live on a USB
  stick. Settings: `state.json`. Logs: `logs\`.
* **A single exe** (the file downloaded on its own, without this README and the
  `desktop-snow.portable` marker) is the standalone edition: it keeps settings and logs in
  `%LOCALAPPDATA%\DesktopSnow` and never writes beside itself. Copy it anywhere - Downloads,
  the desktop - and run it.

## Requirements

Windows 10 (version 2004 or later) or Windows 11, 64-bit. No installer, no Visual C++
Redistributable, no .NET: the runtime is linked into the executable.

## Updating

The app checks GitHub Releases and updates itself: the standalone edition replaces its one
exe, the portable edition unpacks the new archive over this folder. The previous exe is kept
as `DesktopSnow.exe.old` for a moment and removed automatically on the next start.

## Uninstalling

Close the app (`Quit` in the tray menu), delete this folder (portable) or the exe plus
`%LOCALAPPDATA%\DesktopSnow` (standalone).
