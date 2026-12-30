# Klasp product requirements

Klasp is a lightweight microphone processor for Windows 11. It offers an alternative to JUCE-based VST hosts for people who want a native interface, quick tray controls and a microphone that keeps working when a plugin fails.

These are design goals. See the [README](../README.md) for available features, the [architecture](architecture.md) for implementation details and the [audit](reliability.md) for verification results.

## Routing and effects

- Let people choose a capture device and a playback destination. Require an explicit selection on first use. Never switch to a different microphone automatically.
- Support headphones, virtual audio cables and interfaces with loopback through Windows audio endpoints. Klasp does not install a virtual microphone; select a virtual audio cable or loopback playback endpoint as **Output** and choose its matching recording endpoint in the receiving app. Keep self-monitoring opt-in.
- Start with an empty chain. Offer built-in high-pass filter, high shelf, compressor, and limiter effects. Allow any stage to be added, moved, disabled, or removed. Load third-party VST3 effects only when selected.
- Save one configuration with the device IDs, ordered chain and bypass settings. Keep separate plugin snapshots for each instance. Offer recovery from a valid backup.
- Show levels and clipping at the input, output and each effect. Identify unavailable devices and failed plugins.

## Window and lifecycle

- Preserve native title-bar controls, window dragging, maximize and Snap Layouts. Send the window to the tray only when the caption minimize button is clicked.
- Continue processing while hidden. Restore the existing window on relaunch. Closing the window or choosing Quit ends processing and releases the devices and workers.
- Keep mute independent of bypass and preserve both during reconnection. Avoid changing Windows audio defaults.
- Support an optional sign-in launch that starts hidden and waits for the selected devices.

## Reliability checks

| Scenario | Expected behavior |
| --- | --- |
| Launch again while hidden | Restore and focus the existing window without starting another audio stream. |
| Existing instance hangs | Detect an unresponsive instance within a bounded time and offer recovery. Never silently reject the launch. |
| Plugin crashes during scanning or loading | Identify the suspect plugin, skip it on recovery, and allow a deliberate retry. Preserve its saved settings. |
| A running plugin crashes or hangs | Automatically bypass only that effect. Keep the mic and remaining effects working, preserve mute, and show the fault in the tray. Try reloading the saved plugin state in the background. Restore the effect only after a successful test. If retries fail, leave it bypassed and offer manual retry. |
| Microphone disconnects or Windows resumes | Show device status and reconnect when the selected device returns. Avoid silently switching microphones. |
| Windows Explorer restarts | Restore the tray icon without interrupting processing. |
| Quit and immediately relaunch | Open normally with the saved chain and no leftover process holding the device. |

## Diagnostics

Expose queue losses, fallback frames, underruns, per-plugin bypass reasons and measured or unconfirmed alignment delay. Keep a shareable snapshot of the last streaming session across engine restarts. Keep identifiers, audio and plugin state out of reports. Never block playback to format or copy them.

## Roadmap (v1.0 scope)

Klasp v0.5.0 includes tray diagnostics, live effect controls, autosave, configuration import and export, per-instance reset, resource and latency readouts, and device alerts. The installer downloads missing runtimes on demand.

The [eight-hour synthetic soak](reliability.md#2026-12-22--eight-hour-synthetic-soak), [live hardware continuity checks](reliability.md#2026-12-22--live-hardware-continuity-verification), and [performance benchmark baseline](reliability.md#2026-12-24--performance-benchmark-baseline) passed. Windows CI builds Release, runs tests except the interactive WinUI settings test (which passes locally), and publishes both `Klasp-Setup-x64.exe` and `Klasp-windows-x64.zip` with SHA-256 checksums.

### Pre-release priority — audio quality during continuous use

Klasp is a lightweight live microphone VST host. Choose the simplest approach with the lowest measured CPU and memory use that preserves audio quality, latency and reliability. Keep one automatic mode.

- [ ] **Smooth clock drift correction.** Test matched and drifting clocks with different capture and render packet sizes. Filter out scheduling jitter so matched clocks settle at normal speed. Keep buffer occupancy bounded and preserve recovery near empty or full.
- [ ] **Improve interpolation.** Compare the current linear method with a short windowed-sinc filter using precomputed coefficients. Try 16 taps first and evaluate 32 only if needed. Target less than 0.1 dB of gain error through 16 kHz and less than 0.5 dB at 20 kHz across fractional sample positions.
- [ ] **Verify the cost.** Benchmark against the current build with an empty chain and representative plugins. Record CPU, memory, worst-case render time and end-to-end latency. Require no allocations during audio processing, no added end-to-end latency and no increase in underruns, drops or fallback during sustained tests.

### Optional follow-ups

1. **Extended hardware soak.** Measure memory use and performance over a long session on real devices.
2. **Per-stage controls.** Decide whether to keep the single toggle with 20-second hybrid warm standby or split it into Bypass (keep the plugin loaded) and Power Off (unload it immediately).

## Performance validation

Measure latency, CPU, memory and dropouts with representative effects and endpoints, both visible and minimized. Test hot-plugging, sleep and resume on real devices. Use the [testing guide](testing.md) to distinguish synthetic checks from hardware results.
