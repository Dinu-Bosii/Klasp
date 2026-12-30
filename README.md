# Klasp

[![Build](https://github.com/Dinu-Bosii/Klasp/actions/workflows/windows.yml/badge.svg)](https://github.com/Dinu-Bosii/Klasp/actions/workflows/windows.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

Real-time Windows 11 x64 microphone processor with a native WinUI 3 interface, built-in effects, and isolated VST3 plugin hosting.

![Klasp settings window](assets/screenshot.png)

## Quick start

Download `Klasp-Setup-x64.exe` (installer, no admin required if runtimes are already installed) or `Klasp-windows-x64.zip` (portable) from [Releases](https://github.com/Dinu-Bosii/Klasp/releases).

`Klasp-Setup-x64.exe` detects missing **Windows App Runtime 1.7 (x64)** and **Visual C++ x64** prerequisites and offers to download and install them during setup. For the portable zip (or to install them ahead of time):

```powershell
winget install Microsoft.WindowsAppRuntime.1.7 Microsoft.VCRedist.2015+.x64
```

GitHub Releases are currently unsigned. If Windows SmartScreen prompts on `Klasp-Setup-x64.exe`, select **More info** and then **Run anyway**. If Windows Smart App Control blocks unsigned executables, build Klasp from source using the commands below.

## Key behaviors

- **Isolated VST3 workers.** Each plugin runs in its own `Klasp.Plugin.exe` process. If a plugin crashes or stalls, Klasp bypasses only that stage, keeps the microphone and remaining effects running, and reloads the plugin with its saved state in the background.
- **Live edits and per-stage toggles.** Gain sliders (double-click to reset to 0 dB), built-in effect parameters, and per-stage power toggles update live without restarting audio. Click a built-in row to expand or hide its controls. Toggling an active VST3 stage off bypasses it immediately and keeps its worker warm for 20 seconds (paused while its editor window is open) before closing it in the background.
- **Chain management and presets.** Use **+ Add Plugin** to add built-in effects (high-pass filter, high shelf, compressor, and limiter) or VST3 plugins, drag handles to reorder rows, and each row's menu to open plugin settings. Use the chain menu to export or import `.klasp.json` presets with embedded plugin states while keeping your local device selections.
- **Live status bar.** Click `WASAPI / 48 kHz / Stereo` in the bottom right to toggle estimated processing latency, CPU usage, and memory across all Klasp processes. Hover the readout for a process breakdown.
- **Tray, alerts, and recovery.** Clicking the caption minimize button hides Klasp to the tray while audio keeps running. Closing the main window quits Klasp and releases all devices. When a selected input or output device disconnects, Klasp pauses audio, shows a tray notification that opens Settings when clicked, preserves mute and bypass state, and reconnects when the device returns without switching microphones.
- **Preview mode.** Quit Klasp and run `Klasp.exe --preview` to inspect the window without opening audio devices or saving edits.


## Build and test

Requires Git, CMake 3.28+, and Visual Studio 2022 Build Tools (Desktop development with C++ and Windows SDK). Quit Klasp before rebuilding.

```powershell
cmake --preset windows
cmake --build --preset release
ctest --preset release
```

To reuse an existing Steinberg VST3 SDK checkout, pass `-DFETCHCONTENT_SOURCE_DIR_STEINBERG=C:/path/to/vst3sdk` to `cmake --preset windows`.

To create a portable archive (`build/Klasp-windows-x64.zip`) with clean defaults:

```powershell
./scripts/package.ps1
```

## Documentation

- [Architecture](docs/architecture.md), covering the process model, audio timing, and IPC protocol.
- [Requirements](docs/requirements.md), covering product goals and the v1.0 roadmap.
- [Testing](docs/testing.md), covering automated tests, the offline soak, and hardware checks.
- [Reliability audit](docs/reliability.md), covering dated synthetic and hardware verification results.

## Acknowledgements

Developed with OpenAI Codex and Google Antigravity.

## License

[MIT License](LICENSE). Third-party dependencies and plugins retain their own licenses.
