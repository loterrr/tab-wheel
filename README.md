# Alt Tab Wheel

Standalone native Windows C++20 desktop app that turns `Alt+Tab` into a GTA-style 8-sector radial switcher with a grayed-out blurred screen backdrop, radial mouse flick selection, crisp synthesized click sounds, `APPS` / `PINNED` modes, and VSync-paced GPU rendering (60/120/144/240Hz).

## Download

- [Download AltTabWheel-Setup.exe](https://github.com/loterrr/tab-wheel/raw/main/release/AltTabWheel-Setup.exe) (Windows 10/11 64-bit, standalone installer)

> **SmartScreen note:** The installer is unsigned, so Windows may show "Windows protected your PC" on first run — click **More info** -> **Run anyway**.

## Controls

- `Alt+Tab` / `Alt+Shift+Tab`: Open the wheel and step forward/backward across grouped apps
- **Radial Flick**: Centers cursor on wheel open for 1:1 pointer accuracy and restores it on release (optional raw `Relative Mouse Flick` mode with hidden cursor is available in the tray menu)
- `A` / `D`, `Left` / `Right`, or `Mouse Wheel`: Cycle between multiple open windows inside the selected app wedge
- `Q` / `E` or click `APPS` / `PINNED`: Switch between open apps and pinned apps
- `P`: Pin or unpin the selected app (saved to `%LOCALAPPDATA%\AltTabWheel\pinned.json`)
- `X` or `Middle Click`: Close the currently selected window directly from the wheel
- `M`: Minimize the currently selected window
- `1`–`8`: Jump directly to a slot on the current page
- `Esc` / `Right Click`: Cancel without switching

## Build & Install

Requires MinGW-w64 (`g++` and `windres` with C++20 and Windows 10 SDK headers).

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
.\build\AltTabWheel-Setup.exe
```

`AltTabWheel-Setup.exe` installs per-user into `%LOCALAPPDATA%\Programs\AltTabWheel`, creates shortcuts, asks for explicit permission to add Alt Tab Wheel as a Windows startup app, and registers an uninstaller in Windows **Settings -> Apps -> Installed apps**.

You can also run the standalone binary directly without installing:

```powershell
.\build\alt-tab-wheel.exe
```

Optional flags:

- `--preview`: Open the wheel immediately in preview mode
- `--smoke-test`: Initialize renderer, audio, and window enumeration headlessly and exit
