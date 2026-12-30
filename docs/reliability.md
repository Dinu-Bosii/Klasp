# Reliability audit · 16 December 2026

The findings below describe the initial audit. Later sections record fixes and remaining gaps. Plugin A and plugin B refer to two optional test effects. Keep the mic working when effects fail. Minimise should preserve audio. Closing the main window intentionally quits. Third-party plugins are opt-in.

| Priority | Baseline finding | Evidence | Acceptance check |
| --- | --- | --- | --- |
| Critical | Serial 20 ms worker waits can exhaust the 30 ms render target. Global bypass also waits. | src/engine/include/engine/effect.hpp and src/engine/main.cpp | Stall two workers and saturate the DSP queue. Render current dry audio, preserve mute and discard stale replies. |
| Critical | Render heartbeat can progress while capture or DSP has stopped. | src/tray/main.cpp, Tray::tick | Stall each independently. Detect missing packets without treating quiet input as failure. |
| Critical | A device enumeration exception can exit the supervisor. | src/tray/main.cpp, refresh and dispatch | Inject transient errors and missed notifications. Recover the selected endpoints without quitting. |
| Critical | Bypass changes the signal timeline. Plugin delay is only logged. | src/plugin/main.cpp and src/engine/include/engine/effect.hpp | Measure actual delay, align transitions and check speech for gaps and repeats. |
| High | Serial startup blocks routing. Initial load failure and exhausted retries leave effects offline. | src/engine/include/engine/effect.hpp | Start dry, retry independently with capped backoff and verify sustained recovery. |
| High | Lost device notifications, sleep, UI hangs and engine retry exhaustion can require intervention. | src/tray/main.cpp | Exercise resume, audio service restart, UI hangs and reconnect cycles. |
| High | Save failures can go unnoticed. Partial snapshots can replace complete ones. No rollback. | src/plugin/include/plugin/snapshot.hpp, src/plugin/include/plugin/editor.hpp and src/ui/main.cpp | Simulate failed writes, incompatible snapshots and crash recovery. Preserve a verified previous revision. |
| High | Control synchronization and long-term stability need validation. | src/ipc/include/ipc/control.hpp and tests/ | Stress concurrent controls, allocation behavior and resource use for 24–72 hours. |

## Baseline verification

Six offline checks passed. The mock worker recovery test passed 20 further runs. Two installed VST3s ran in dedicated workers and each restored one edited parameter in a fresh instance. Reported delay differed from synthetic signal alignment. These checks did not verify live crash continuity, complete state recovery, hardware reconnection, sleep or sustained operation.

## First remediation pass · 17 December 2026

- **Verified offline** — dry playback through queue exhaustion and ring wrap, stale result rejection, forced DSP delay with two mock workers, asynchronous startup cancellation, independent retry, and capture/DSP progress classification. All six tests passed. The recovery test passed five additional consecutive runs.
- **Implemented, pending hardware validation** — device enumeration retry, periodic disconnected endpoint checks, capture stall restart and automatic resume handling.
- **Pending live validation** — test alignment across bypass and restart on continuous speech. Test live capture, mute, endpoint churn and sleep before unattended use.
- **Still open** — coherent multi-field reads and long-duration qualification.

## Plugin state recovery

New snapshots include an integrity checksum. Legacy snapshots remain readable. A successful replacement retains one previous revision. A damaged primary can fall back to that revision without overwriting it on the next save. A failed restore disables writes for that instance. Losing a previously saved processor or controller stream rejects the new save. The tray and status bar surface backup use and persistence errors.

Plugin snapshot tests used two disposable plugin instances. Both restored an edited controller parameter after checksum corruption of the primary file. Both rejected restoration and further writes after the backup was also corrupted. This did not test a power interruption or every plugin parameter.

## Host configuration recovery

Host saves also validate the staged JSON and retain the previous parseable revision as VSTMic.json.bak. An unreadable primary blocks engine startup. The settings window offers the backup for review, or defaults if neither parses. Save changes explicitly approves the routing. A malformed original is preserved as VSTMic.json.invalid. The backup is validated for format only. An isolated preview with malformed JSON displayed the backup's −5 dB input gain, a review prompt and an enabled Save changes button. Runtime rollback after a failed device or chain change remains open.

## Settings window recovery

Opening an existing window checks its message pump with a bounded wait. A second check follows after two seconds, with a longer grace period during startup. If both fail, the user may discard pending edits and restart the UI. A final check avoids replacing a recovered window. The engine is independent. Verified in an isolated preview with a deliberately unresponsive mock UI. After confirmation the supervisor stayed alive and launched a replacement. No audio engine ran in this test. If the supervisor itself stalls, an interactive relaunch checks responsiveness twice and verifies the owner and executable path. The default response is to leave the existing instance alone. Only explicit confirmation and a final failed check permit termination. A replacement starts muted. Unattended background launches cannot force takeover. The tray.relaunch test passed with disposable processes for normal forwarding, declining recovery and confirming replacement. The test did not interrupt a real audio session.

## Meter publication

Fixed an unreachable interval reset after latency reporting. The DSP regression test now verifies that the first 80 ms peak is held through seven subsequent 10 ms packets, then cleared at the next publication.

## Paced offline runs

The opt-in DSP test generates 480-frame packets at 10 ms intervals, using fresh plugin instances without loading user snapshots. Both initial one-minute runs completed 6,000 packets without queue loss, underruns, ring overflow or nonfinite samples. Both failed the stricter zero-fallback check.

| Run | Peak DSP time | Plugin A / Plugin B bypasses | Dry fallback | Expired frames |
| --- | ---: | ---: | ---: | ---: |
| 1 | 22.79 ms | 0 / 3 | 480 frames | 480 |
| 2 | 7.30 ms | 0 / 0 | 1,440 frames | 1,440 |
| 3 (instrumented) | 7.10 ms | 0 / 0 | 0 frames | 0 |

A fast DSP callback alone does not ensure timely delivery. The harness now matches the engine's I/O thread priority and measures input wakeup lag, queue wait and total processing time. It keeps the original fixed timeline, so a scheduling stall can result in several closely spaced submissions. The third run completed all 6,000 packets with no loss or fallback. Peak input lag was 3.25 ms, queue wait 0.48 ms and submission to completion 7.12 ms. This single run does not explain the earlier misses. Live WASAPI and long-duration results are still required.

## Shared controls

The tray, engine and UI use aligned Windows interlocked operations for each mapped control, progress counter and meter. Mute and bypass toggle atomically across processes. The status test exercised the real mapping from two processes over ten consecutive runs. Each run verified 200,002 counter increments and the final parity of both toggles. This guarantees individual word updates. A full multi-field snapshot can still span two audio packets.

## Engine retries

Transient engine exits, startup failures and stalled streams retry indefinitely. Deadlines increase from 1.5 s to 60 s and reset after one minute of stream progress. An explicit restart or reconnect clears the delay. Invalid settings and duplicate engines remain distinct from runtime errors. Offline tests exercise eight failures, boundary timestamps and reset. Windows service interruption and real device churn still need live validation.

## Delay compensation

Each VST3 retains up to 250 ms of stereo input for local failure bypass. The worker manager compares two adjacent 2,048-frame windows against the input history. A match needs correlation of at least 0.40 in both windows, agreement within four frames and a 0.03 margin over peaks more than eight frames away. Inconclusive observations now retry after one second of processing. Data stays in memory. Until a match, the reported delay is used within that limit. Longer delays default to zero. A replacement must refill its delay before a 5 ms fade into processed audio. A failed stage decays its last boundary offset over the same interval.

The render ring tracks aggregate latency per completed packet. Missing packets use the last valid delay. Global bypass and return to processed audio fade over 5 ms while both signals exist. Emergency fallback selects dry immediately. The cumulative limit is 500 ms. Synthetic checks cover delay detection, silent input, re-entry and missing results. Delay estimates can be ambiguous for periodic or heavily transformed input. A VST3 latency-change request pauses that worker at a block boundary. Its controller thread reactivates the component and queries latency. New worker generations and changed latency revisions restart calibration and discard obsolete measurements. The engine retains the existing fallback while the worker is busy. The mock worker changed delay by 120 frames and the test checked the transition at the boundary, during refill and after the fade. A separate disposable test invoked the callback and successfully reactivated Plugin A and Plugin B. Neither plugin was observed initiating a live latency change.

Run `recovery_test.exe --measure "<absolute module path>"` in the Release folder for three synthetic observations in a fresh worker. Plugin A measured 1,694 frames on all three despite reporting 3,262. Plugin B reported zero and all three observations were inconclusive. The engine retains the reported value until a confident match. Neither result verifies audible recovery on live speech.

## Architecture refactor · 19 December 2026

All seven baseline tests passed before the refactor. The reorganized Release suite passed all ten checks, including independent configuration, UI and IPC tests. See [architecture](architecture.md) and [testing](testing.md).

A 60-second synthetic run through the saved chain processed 6,000 packets per plugin with Plugin A and Plugin B. No plugin bypasses, fallback frames, expired results, queue losses, underruns, drops or nonfinite samples occurred. One DSP packet exceeded 10 ms, peaking at 19.06 ms. The longest interval from submission to completion was 19.15 ms. The run did not measure physical device latency, sleep recovery or long-term stability.

## Phase 1 reliability and performance · 19 December 2026

The release harness exercised the saved chain using 480-frame packets, fresh workers for plugins A and B and synthetic input. Each run submitted 6,000 packets over 60 seconds. The [testing guide](testing.md) defines the counters and measurement boundaries.

| Run | DSP p50 / p95 / p99 / p99.9 (ms) | DSP peak (ms) | Packets over 10 ms | Plugin A / Plugin B bypasses | Result |
| --- | --- | ---: | ---: | ---: | --- |
| Baseline with external process sampling | unavailable | 10.73 | 2 | 0 / 3 | Failed |
| Percentile measurements | 2.9 / 4.5 / 4.9 / 5.3 | 8.12 | 0 | 0 / 0 | Passed |
| Final with bypass reasons | 2.8 / 4.3 / 4.7 / 5.2 | 8.31 | 0 | 0 / 0 | Passed |

The baseline processed every packet without dry fallback, queue loss, expired results, underruns, drops or nonfinite output. Three Plugin B bypasses still failed the run. The old counters cannot attribute those to the worker or the shared deadline. No scheduling or buffer changes were made.

### Resource sample

On a test system with 12 logical processors, external samples five seconds apart covered about 50 seconds including worker initialization. Average CPU as a share of machine capacity was 0.14% for the harness and 0.82% and 2.17% for the two workers. Private allocations at the last sample were 2.31, 2.55 and 86.59 MiB respectively. The larger worker grew from 35.82 MiB during startup. Both worker handle counts were stable at 160 and 191 over the final 40 seconds. These figures exclude the tray, UI and WASAPI. This short sample cannot establish leak freedom or idle host cost.

### Verification and remaining work

Independent review and Release CTest passed all ten tests. The recovery test injected a delayed reply, exit, hang and nonfinite final sample into one simulated worker. It checked unchanged input on failure, increasing retry waits through the five-second delay and successful processing by a second worker during recovery. The soak uses fixed-size timing histograms and a 64-bit invalid-sample count on Windows x64.

Both instrumented runs had zero playback losses, fallback frames and nonfinite samples. Peak submit-to-processed times were 8.14 and 8.33 ms. The two clean runs do not establish a performance improvement or resolve the intermittent bypass. Next, collect a longer trace with bypass reasons and resource samples. Live device reconnection, sleep and resume, end-to-end latency and listening checks remain outstanding.

## Overnight launcher trial · 19 December 2026

Independent review verified the [detached launcher](testing.md#overnight-run) with 15 seconds of synthetic processing and three-second resource sampling. The CSV captured the host and both workers. Plugin A and Plugin B each processed 1,500 packets without bypasses. One DSP packet exceeded 10 ms (16.27 ms peak). Playback had no fallback, expiration, loss, underruns, drops or invalid samples. A separate STOP trial cancelled the run and released the test and worker processes. The Windows wake request succeeded. Actual overnight wakefulness and long-term stability remain unverified.

## First-run device selection

New and legacy configurations without a saved route require explicit input and output selection. All ten automated tests passed. Isolated checks verified that the engine reports missing setup and that the tray smoke test exits promptly. These checks did not open an audio stream.

## Alignment and queue timing · 20 December 2026

A prior eight-hour synthetic run completed 2,880,000 packets with no queue loss, underruns or dry fallback. It failed the zero-bypass criterion. Of 122 stage bypasses, 103 occurred after the shared 10 ms budget ran out and 19 while replies were pending. These totals cannot identify the cause of the upstream stalls.

The engine now timestamps packets on submission and shares a nominal 16 ms deadline across plugins. Queue time consumes this budget. The buffer target remains 30 ms. The 10 ms counter still tracks the synthetic packet cadence. Parameter edits invalidate calibration even when a plugin does not signal a change. The previous tap stays active while the engine measures again. Deploy the engine and worker together because their shared block layout changed.

With synthetic speech at 48 kHz, plugin A reported 3,262 frames and measured 1,694. Plugin B reported zero with both configurations. It measured about 960 frames with its defaults and 3,360 with 50 ms of lookahead enabled. Isolated observations sometimes failed confidence checks. These are configuration-specific results, not constants for the engine.

An independent 60-second run with copies of both snapshots measured 1,694 and 3,360 frames in the full chain. All 6,000 packets passed both stages. DSP median was 2.3 ms, p99 was 4.4 ms and one packet exceeded 10 ms with a peak of 11.84 ms. Submission to processing completion peaked at 11.85 ms. No bypasses, dry fallback, expirations, queue losses, underruns, drops or nonfinite samples occurred.

The final Release build passed all ten automated tests, including a simulated parameter edit that changes measured delay from 120 frames to zero without changing the reported value. A separate 60-second default-state tone and noise soak processed 6,000 packets per plugin with zero bypasses, deadlines over 10 ms, fallback, expiration, queue loss, underruns, drops or invalid samples. Peak DSP was 6.08 ms. Neither delay was confirmed with this signal. The short runs do not establish overnight reliability, audible transition quality or end-to-end hardware latency.

## 2026-12-20 — Tray diagnostics

The v2 control mapping adds transport and per-stage counters. The I/O thread publishes queue rejections and rejected late results on failure. Overflow totals and DSP stage statistics update at the 80 ms meter cadence. The tray formats reports on demand and retains the previous streaming snapshot in memory when replacing an engine. Update all executables together.

Each counter is atomic. A snapshot can span adjacent packets, a stalled worker can leave stale values and the last partial interval can be missing after a crash. Counts are unsigned 32-bit totals. A frame counter incrementing continuously at 48 kHz wraps after about 24.9 hours. Counts describe the internal transport, not physical endpoint losses.

All ten Release tests passed, including missing-plugin offline counts at the saved index, late packet rejection, underruns, report rendering and reset. Two synthetic 60-second runs each processed 6,000 blocks per plugin. Neither run had processing times over 10 ms, bypasses, fallback, expired frames, queue losses, underruns, drops or invalid samples. Final DSP median was 2.3 ms, p99 was 4.2 ms and maximum was 6.37 ms. Neither plugin delay was confirmed with the synthetic signal. These tests used default plugin state and no hardware. Live tray navigation, clipboard transfer and report retention during device churn still require the manual checks in testing.md.

## 2026-12-21 — Regression checks

The [test audit follow-up](test-audit.md#follow-up-verification) records eight detected mutations and the remaining hardware gaps. Antigravity reviewed the changes using Gemini Neon Medium. Codex ran Release CTest and the isolated fault injections.

A 60-second synthetic preflight processed 6,000 packets per plugin. One DSP call exceeded 10 ms. Maximum DSP time was 16.86 ms. There were no bypasses, fallback frames, expired results, queue losses, underruns, drops or invalid samples. Both delays remained unconfirmed. This run used default plugin state and overlapped local build work.

## 2026-12-21 — Live settings and automatic saves

All ten local Release tests passed. The chain test covers partial, stale and invalid parameter updates and a compressor gain transition. The UI test exercises live filter edits through a private mapping, a restart during an edit, delayed saving, closing with a pending edit, recovery approval, preview isolation and a failed save. A separate preview left the saved JSON unchanged. Antigravity reviewed the changes and rechecked the restart and autosave fixes.

Two 60-second synthetic runs each processed 6,000 blocks per plugin. The first failed with one call over 10 ms (21.72 ms peak), 480 expired frames and 480 dry fallback frames. The repeat passed with a 4.82 ms peak and no late or fallback frames. Both runs had zero plugin bypasses, queue losses, underruns, drops and invalid samples. Neither confirmed plugin delay. The original timing spike remains unexplained. Hardware hot-plug, audible transitions, global shortcut conflicts and plugin relocation still need interactive verification.

## 2026-12-22 — Synthetic soak pacing

The failed overnight run recorded a maximum wakeup delay of 74.324 ms, 8 expired blocks and 1 rejected submission. The counters cannot establish the exact sequence or the cause of the delay. In a controlled synthetic replay, a 78.86 ms input delay reproduced 9 fallback blocks without plugin bypass. A rebased synthetic trial with an 86.68 ms delay had zero fallback, though the wall-clock gap remains.

`tests/integration/soak.hpp` now rebases future 10 ms deadlines on the actual wake when a wakeup is a full period (10 ms) or more late, preserves normal cadence under smaller jitter, records real lateness before rebasing and retains all packets, DSP budgets and failure criteria. `tests/integration/chain.cpp` adds a deterministic simulated-time check covering stall rebasing, the following deadline, normal jitter and late reporting. Production code is unchanged. Live hardware scheduling remains unverified.

All 10 Release tests passed. A repeat with an injected stall recorded one late wakeup at 84.82 ms. Both plugins processed all 300 packets without bypass, fallback or queue loss. The 60-second synthetic preflight processed 6,000 packets with a peak DSP time of 8.69 ms and no deadline misses, fallback, expired frames, queue loss, underruns, drops or invalid samples.

## 2026-12-22 — Eight-hour synthetic soak

Run `20261222-012058-20800` passed from 01:20:59 to 09:21:11 UTC on revision `543c9d0`. Both enabled plugins processed all 2,880,000 packets with zero bypasses. The harness recorded no fallback frames, expired frames, queue losses, underruns, drops or nonfinite samples.

| Timing | Median | p99 | p99.9 | Maximum |
| --- | ---: | ---: | ---: | ---: |
| DSP processing | 2.0 ms | 4.2 ms | 5.8 ms | 16.04 ms |
| Submission through processing | 2.0 ms | 4.2 ms | 5.9 ms | 16.05 ms |

176 DSP calls exceeded the 10 ms packet period. No input wakeup or DSP queue wait exceeded 10 ms. The longest wakeup delay was 7.45 ms, so the overnight run did not exercise the new stall handling. The injected replay above covers that case. One plugin’s alignment delay remained unconfirmed.

The test used synthetic input and copies of saved plugin snapshots. These timings exclude physical devices and do not establish end-to-end microphone latency or audible continuity.

## 2026-12-22 — Live hardware continuity verification

Hardware checks ran on Windows 11 with a physical USB microphone, headphones output, VB-Audio Virtual Cable and the saved chain (built-in high-pass, Plugin A, Plugin B, high shelf, compressor).

- **Virtual cable baseline (`cable_test.exe`)** — Passed (`997 Hz` return amplitude `0.003638`, `46,560` received frames).
- **Live engine probes (`--probe` 5 s and `--stress` 30 s)** — Both passed with silent output: `499` and `2,999` blocks respectively, `0` dry fallback frames, `0` DSP queue drops, `0` expired frames, `0` underruns, `0` dropped frames and `0` plugin bypasses. Both plugins measured alignment delay (`1,694` and `3,360` frames).
- **Interactive live audio** — Live built-in effect edits, microphone disconnect/reconnect, and Windows sleep/resume all recovered audio automatically.
- **Live plugin worker crash** — Terminating Plugin A's worker process while streaming kept the microphone and Plugin B running with `0` dry fallback frames, `0` queue rejections, `0` late DSP frames and `0` output underruns across `9,412` captured blocks (`1` worker failure, `1,045` offline blocks during reload, automatic recovery with `1,694` frames re-measured).
- **UI fix** — Fixed VST3 rows showing `Loading` while waiting on a disconnected microphone; `Loading` now appears only when the engine is actively starting or restarting. All 10 Release CTest checks passed.

## 2026-12-24 — Performance benchmark baseline

Reproducible baseline collected via `pwsh -NoProfile -File .\scripts\benchmark.ps1` on Windows 11 (12 logical processors, Release revision `0a81bb7`).

### DSP processing & WASAPI cable latency

- **Built-in defaults only (HPF + high shelf + compressor, 30 s, 3,000 packets):** DSP `p50/p95/p99/p99.9 = 0.1 / 0.1 / 0.1 / 0.1 ms` (max `0.10 ms`); submit-to-processed `0.1 / 0.1 / 0.1 / 0.3 ms` (max `0.67 ms`); `0` fallback, `0` expired, `0` queue loss, `0` underruns, `0` drops.
- **Saved chain with Plugin A and Plugin B (fresh workers, default plugin state, 30 s, 3,000 packets):** DSP `p50/p95/p99/p99.9 = 2.4 / 3.5 / 4.2 / 5.3 ms` (max `15.73 ms`, 1 packet > 10 ms); submit-to-processed `2.4 / 3.5 / 4.2 / 5.4 ms` (max `15.83 ms`); `0` plugin bypasses, `0` fallback, `0` underruns.
- **Raw WASAPI VB-Audio Virtual Cable round-trip (`cable_test.exe --latency`, n = 4):** median `124.84 ms` (range `115.48–125.77 ms`), `1,056`-frame (`22 ms`) capture and render buffers.

### Live process-tree CPU and memory (16 s warmup, 15 s steady-state sample, 1 s cadence)

| Mode | Process | Median CPU (% of machine) | Max CPU (%) | Median Private (MiB) | Median Working Set (MiB) | Handles | Threads |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Tray-only (`--background`) | `VSTMic.exe` | 0.00 | 0.00 | 2.07 | 13.81 | 192 | 6 |
| Tray-only (`--background`) | `VSTMic.Engine.exe` | 0.00 | 0.26 | 3.01 | 12.98 | 219 | 8 |
| Tray-only (`--background`) | `VSTMic.Plugin.exe` (Plugin A) | 1.42 | 1.66 | 86.64 | 95.40 | 185 | 6 |
| Tray-only (`--background`) | `VSTMic.Plugin.exe` (Plugin B) | 0.77 | 1.02 | 2.64 | 16.81 | 154 | 3 |
| **Tray-only total** | **4 processes** | **2.18** | **2.44** | **94.36** | **138.99** | **750** | **23** |
| UI visible | `VSTMic.exe` | 0.00 | 0.00 | 2.05 | 13.81 | 193 | 6 |
| UI visible | `VSTMic.Engine.exe` | 0.13 | 0.13 | 3.00 | 12.98 | 219 | 8 |
| UI visible | `VSTMic.Plugin.exe` (Plugin A) | 1.28 | 1.41 | 86.27 | 95.04 | 185 | 6 |
| UI visible | `VSTMic.Plugin.exe` (Plugin B) | 0.77 | 1.16 | 2.64 | 16.81 | 154 | 3 |
| UI visible | `VSTMic.UI.exe` | 0.64 | 0.88 | 92.93 | 106.76 | 1004 | 55 |
| **UI visible total** | **5 processes** | **2.70** | **3.34** | **186.90** | **245.39** | **1755** | **78** |

**Limiter & notes:** In tray-only mode, VSTMic host overhead (`VSTMic.exe` + `VSTMic.Engine.exe`) is under `0.15%` CPU and `5.1 MiB` private memory; over 94% of memory and CPU belongs to the third-party neural plugins. Opening the WinUI 3 settings window adds ~`0.6%` CPU and ~`93 MiB` private memory (released when running tray-only). Single-run baseline on one machine; multi-hour hardware memory-leak stability remains in the optional extended hardware soak.

## 2026-12-26 — Code review refactor and optimization pass

Applied fixes, performance optimizations, and deduplication across `src/`:

- **Bug fix (deferred preset snapshot persistence):** `SettingsView::importConfig()` now stages imported VST3 snapshots in memory (`pendingStates`) when devices are not yet selected or during recovery, and `commit()` writes them to `PluginState/<id>.bin` (removing written files on failure so retry remains intact). Removed duplicate `rack.onResetPlugin` wiring in `importConfig()`.
- **Shared-memory reads:** Replaced `InterlockedCompareExchange(&bits, 0, 0)` with acquire-only `ReadAcquire(&bits)` in `SharedWord::operator T()` (`src/ipc/include/ipc/control.hpp`) and read-only `Worker` metadata accessors (`src/engine/include/engine/effect.hpp`).
- **Config & UI performance:** Replaced JSON round-trip validation in `serializeSettings()` with direct `validateSession()`, replaced JSON-serialized `routingKey()` with structural `RoutingKey` comparison, measured the meter `L"-"` width once in `StageMeter::addScale()`, cached UI brushes and `editorEnabled` state in `Rack`, avoided `std::filesystem::path` allocations in `ProcessMetrics::sample()`, computed `DelayProbe` prefix sums once per `measure()`, and paired stereo state in registers in `Biquad::apply()`.
- **Deduplication:** Extracted `src/config/include/config/snapshot_format.hpp` (`VMS1`/`VMS2` header and FNV-1a checksum) and `src/ipc/include/ipc/winutil.hpp` (`executableDir()` and `newGuidString()`).

### Verification

- **Release build:** Succeeded cleanly (`cmake --build --preset release`).
- **CTest (`ctest --preset release --output-on-failure`):** `10/10` passed in `11.52 s`, including `config.settings` and `ui.settings` (with a new regression test verifying deferred preset snapshot staging and persistence on commit).
- **60-second synthetic soak (`dsp_test.exe --soak 60`, saved chain with fresh workers):** Exited `1` due to a single transient stall in Plugin B:
  - Packets `6000/6000`; `DSP >10ms`: `1` (max `20.31 ms`); `DSP queue waits >10ms`: `1` (max `10.13 ms`); `Input wakeups >10ms late`: `0` (max `1.16 ms`); max submit-to-processed `20.42 ms`.
  - Fallback frames: `480`; expired: `480`; queue loss: `0`; underruns: `0`; drops: `0`; nonfinite samples: `0`.
  - `DSP ms (p50/p95/p99/p99.9)`: `2.7 / 4.2 / 5.0 / 5.8`; `Submit to processed ms`: `2.7 / 4.2 / 5.0 / 5.8`.
  - Plugin A: `6000` processed, `0` bypassed. Plugin B: `5997` processed, `3` bypassed (`0` offline, `0` no budget, `3` reply pending, `0` worker failure).
- **Unverified:** Live hardware check with physical endpoints and a repeat soak to confirm whether the single 20.31 ms stall in Plugin B was transient OS/plugin jitter.

### Follow-up: IPC constants, tray cleanup, and device-unavailability alerts

- **IPC constants:** Centralized `trayWindowClass`, `settingsWindowProp`, `restartAudioMessage`, `openEditorMessage`, and `discardEditorStateMessage` in `src/ipc/include/ipc/messages.hpp` across tray, UI, `EngineClient`, and plugin editor.
- **Tray cleanup:** Extracted `src/tray/include/tray/shell.hpp` (clipboard, balloon notifications, startup registry helpers), replaced 128 KB stack buffers in `src/tray/include/tray/relaunch.hpp` with `executablePath()` and a heap buffer.
- **Device-unavailability alerts:** Added `src/tray/include/tray/alerts.hpp` (`DeviceAlert`) with per-phase deduplication and click-to-open-settings (`NIN_BALLOONUSERCLICK`) in `src/tray/main.cpp`. Added deterministic `DeviceAlert` unit checks in `tests/unit/status.cpp`.

### Follow-up: Live stage toggles and 20-second hybrid warm standby

- **Protocol & lifecycle:** Bumped control mapping to `.v4` with per-slot `enabled` flag (`src/ipc/include/ipc/control.hpp`, `client.hpp`). Stages started disabled remain unloaded; disabling an active VST3 bypasses it immediately, drops its latency contribution to `0`, and keeps its worker warm for `20 s` (paused/resetting while its native editor window is visible) before shutting down gracefully in the background. `src/plugin/main.cpp` flushes queued editor parameter changes with a 64-frame silent `process()` call on graceful shutdown.
- **Independent reviews:**
  - **Claude Opus 5.5 (Low)** (`agy`) caught a lost-wake race on rapid disable → re-enable (`WaitResult::resume`), duplicated built-in toggle code (`processBuiltin()`), oversized packet fallthrough, stale `editorHwnd` while warm, and `return` vs `continue` in `SettingsView::publish()`. All fixed, plus a back-to-back disable → re-enable regression test in `tests/reliability/recovery.cpp`.
  - **Codex** (`codex exec review --uncommitted`, `gpt-6.1-sol`, medium effort) caught a P2 bug where editing a disabled built-in effect, autosaving, and then re-enabling it left the engine using stale parameters. Fixed by republishing built-in parameters before enabling in `SettingsView::publish()` and reading/resetting state on re-enable in `SignalChain::processBuiltin()`, plus polling pending replies while warm and unconditionally transferring queued editor changes on graceful shutdown. Regression tests added in `tests/integration/ui.hpp` and `tests/integration/chain.cpp`.
- **Unverified:** Live hardware check with third-party VST3 plugins (editor-visible countdown pause, audible continuity during toggle, and shutdown parameter flush on a real split processor/controller plugin).

## 2026-12-27 — Full crash, resource, and code-hygiene audit

Audited `src/`, `scripts/`, and `CMakeLists.txt` with Claude Sonnet 5.5 (Low) reviewing `config/`, `tray/`, `scripts/`, and `CMakeLists.txt`, and applied all 15 fixes (`C1` to `C6`, `R1` to `R5`, `U1` to `U4`):

- **Crash and termination hardening (`C1` to `C6`):** Caught unexpected exceptions in `Effect::manager` and `route()`'s `dsp` `std::jthread` (avoiding `std::terminate()`), replaced `std::terminate()` in `VSTMic.Plugin.exe`'s STA wait loop with a clean stop-and-exit break, switched `SettingsView::updateFooter()` from `swprintf_s` to `_snwprintf_s(..., _TRUNCATE)`, rejected `INVALID_HANDLE_VALUE` in `Handle`, passed the main window `HWND` to file dialogs via `View::pickFile()`, capped `readSettings()` at 1 MiB, and null-checked `CreatePopupMenu()` in `Tray::menu()`.
- **Resource reductions (`R1` to `R5`):** Replaced per-sample `std::min_element` in lookahead `Limiter::apply()` with an O(1) sliding minimum over `float` targets, guarded `Editor::warmView()` with `Snapshot::restored()` so fresh plugins skip view creation, deferred `rack.discover()` until **+ Add Plugin** or **Import config…** with pre-extracted sort stems, cached the tray icon color and `Routing::enumerator`, raised unplugged tray reconcile polling from 5 s to 30 s, and cached `settingsPath()` with a growing buffer.
- **Hygiene and deduplication (`U1` to `U4`):** Unified `parseSettings()` and `validateSession()`, extracted `View::pickFile()` and `View::envVar()`, deleted unused `DeviceAlert::reset()`, cleaned up temp files on failed `saveSettings()`, added explicit `<cstring>` and `<stdexcept>` includes in `src/config/settings.cpp`, and cached `Effect::warningCode` as an atomic instead of dereferencing `worker` across threads.

### Verification

- **Release build:** Passed (`cmake --build --preset release`).
- **CTest (`ctest --preset release --output-on-failure`):** `10/10` passed in `11.75 s`, including new regression checks for lookahead `Limiter` sliding-minimum recovery (`audio.dsp`) and rejecting `VSTMic.json` over 1 MiB (`config.settings`).
- **60-second synthetic soak (`dsp_test.exe --soak 60`, saved chain with fresh worker):** Passed (`exit 0`).
  - Packets `6000/6000`, `DSP >10ms`: `0` (max `5.24 ms`), `Input wakeups >10ms late`: `0` (max `1.51 ms`), `DSP queue waits >10ms`: `0` (max `0.15 ms`), max submit-to-processed `5.26 ms`.
  - Fallback frames: `0`, expired: `0`, queue loss: `0`, underruns: `0`, drops: `0`, nonfinite samples: `0`.
  - `DSP ms (p50/p95/p99/p99.9)`: `1.2 / 2.2 / 2.8 / 3.8`; `Submit to processed ms`: `1.2 / 2.3 / 2.8 / 3.8`.
  - Plugin A: `6000` processed, `0` bypassed, alignment `3262` frames unconfirmed.
- **Unverified:** Live hardware check with physical endpoints.

### Follow-up: Version cache fix and Codex review

- **CMake version cache fix:** Replaced the cached `VSTMIC_VERSION` variable in `CMakeLists.txt` with `unset(VSTMIC_VERSION CACHE)` and an optional `VSTMIC_VERSION_OVERRIDE` cache variable (default empty, falling back to `PROJECT_VERSION`). Updated `.github/workflows/windows.yml` to pass `-DVSTMIC_VERSION_OVERRIDE`. Rebuilding updated both `VSTMic.Engine.exe --version` (`VSTMic 0.3.4`) and `VSTMic.UI.exe` `ProductVersion` (`0.3.4`).
- **Codex review (`codex exec review --uncommitted`, `gpt-6.3-astra`, medium effort):** Found three P2 issues, all fixed:
  - `src/plugin/main.cpp`: On `MsgWaitForMultipleObjects` failure, set `activated = false` and signal `resumed.value` before `ipc.request.value` so the audio thread cannot hang in the latency handshake during `audio.join()`.
  - `src/engine/main.cpp`: Record `dspFailed` in `route()`'s `dsp` `std::jthread` catch handler and propagate a nonzero exit status (`2`) instead of reporting success.
  - `tests/integration/config.cpp`: Test the 1 MiB `readSettings()` limit with valid JSON padded past 1 MiB (and verify the unpadded object loads cleanly) instead of whitespace-only input.

### Follow-up: Structural enforcement (`/correct`)

Encoded recurring failure classes from the last 25 commits into types, `static_assert`s, shared tables, and a repo check script (`scripts/check.ps1`) wired into CTest (`repo.checks`) and CI:

- **Shared-memory IPC metadata (`shared-word-ipc`):** Extracted `SharedWord<T>`/`Counter` into `src/ipc/include/ipc/shared_word.hpp`, converted all 7 `Block` metadata fields in `src/ipc/include/ipc/channel.hpp` from raw `volatile LONG`/`LONG` to `Counter`, and added `is_standard_layout_v<Block>`, `is_trivially_destructible_v<Block>`, and `sizeof(Block)` `static_assert`s.
- **Built-in effect kinds:** Added `builtinKinds[]` and compile-time consistency `static_assert`s in `src/config/include/config/parameters.hpp`, reused it in `settings.cpp` and `rack.hpp`, and added a `createProcessor()` loop check in `tests/integration/chain.cpp`.
- **Worker thread termination and lost wakes (`guarded-threads`, `no-terminate`):** Added RAII `FinishGuard` and `try`/`catch (...)` around `VSTMic.Plugin.exe`'s audio `std::jthread` so `finished.value` is always signaled on exit or exception.
- **Fixed-size path buffers and aborting format calls (`single-win32-helpers`, `no-aborting-swprintf`):** Reused `executablePath()` and dynamic `RegGetValueW` sizing in `src/tray/include/tray/shell.hpp`, and replaced the remaining `swprintf_s` calls in `src/ui/settings_view.hpp` with `_snwprintf_s(..., _TRUNCATE)`.
- **CI/CTest gate:** Added `scripts/check.ps1` and registered `repo.checks` in `tests/CMakeLists.txt`. Added the enforcement table to `AGENTS.md`.

## 2026-12-27 — Worker lifecycle and IPC follow-up

Antigravity handoff for conversation `97f748c9-677d-4501-a55d-4bfd11d3c7b6`. The investigation started at `9b33e14`. Review the implementation with `git diff 9b33e14..ef5bc66 -- src tests`. The [architecture](architecture.md#live-edits-and-persistence) describes the v6 mapping. Rebuild and deploy all processes together.

| Reproducer at baseline | Change | Local result after the fix |
| --- | --- | --- |
| Reactivation threw while the audio thread waited for resume. The 1.5 s watchdog fired. | `c399da0` signals failure and wakes the audio thread before unwinding. | The harness caught the exception and returned without the watchdog. |
| Closing a split editor during a lookahead edit produced 480 frames of delay but reported zero. | `c399da0` delivers queued changes before querying latency. | The impulse arrived 480 frames later and the effect reported 480. |
| A continuously invalidated view starved reactivation. | `c399da0` checks worker events before waiting for more window messages. | The paint probe reported 480 frames, zero pending replies and zero failed workers. Checking only the failure count missed starvation in an intermediate build. |
| A 160 ms activation after 5.1 s with the editor open caused a restart. | `c399da0` counts latency notifications as editor activity for hang detection. | The editor stayed visible, the latency updated and the worker survived. Packets still use the normal DSP budget. |
| A standby edit changed gain to 0.8 but a crash restored 0.25. | `c399da0` defers saving until the processor acknowledges the edit. | Both live and restored gain were 0.8. |
| Shutdown skipped saving after a 20 ms packet exceeded its 2 ms budget. | `fb0a016` drains the pending reply before sending the shutdown request. | The probe saw one pending reply and a saved snapshot. `plugin.recovery` also verifies the worker receives the shutdown request. |
| Disabling during startup left a hidden worker alive beyond 20 seconds without further packets. | `fb0a016` publishes a successful start only while the stage is starting. | The worker PID cleared. `plugin.recovery` gates startup with events and checks graceful retirement. |
| The first warm or cold enable packet reported an unavailable plugin. | `fb0a016` and `ef5bc66` distinguish startup from failure at the packet boundary. | Both paths reported loading and zero faults. `engine.chain` checks re-enable. |
| A disabled plugin still contributed 512 frames to the UI. | `ef5bc66` clears the latency word on disable. | The client reported zero plugins and zero frames. `engine.chain` checks immediate removal. |
| Concurrent reads combined delay and measurement status from different publications. | `ef5bc66` packs both into one word per slot. | `ipc.client` checks 10,000 reads against the two allowed pairs. |
| A rejected toggle changed a replacement engine's slot. | `ef5bc66` conditions the write on the generation in the slot. | `ipc.client` rejects a stale write and accepts the current one. `ui.settings` checks live toggles after a restart. |
| Wrapping a parameter version to zero lost a valid edit. | `ef5bc66` skips the empty version. | `audio.status` read the new 123 Hz value across wraparound. |

**Verification.** Codex ran `cmake --preset windows`, `cmake --build --preset release` and `ctest --preset release`. All 11 passed on the interactive desktop. The sandbox alone could not start the WinUI test. The handshake crash probe returned the original dry sample of 0.5. Rapid toggles recovered with zero worker failures in the healthy case. The separate deliberate crash run registered 12 failures and processed 27 blocks.

The final `build/windows/bin/Release/dsp_test.exe --soak 60` processed 6,000 of 6,000 synthetic packets. DSP time peaked at 7.9163 ms and submission to completion at 9.4267 ms. There were zero DSP calls over 10 ms, bypasses, fallback frames, expired frames, queue losses, drops, underruns or nonfinite samples. Alignment remained unconfirmed. This run did not measure live microphone continuity.

**Independent review pending.** Antigravity returned quota errors for Gemini Neon Medium and Claude Opus 5.5 Medium. Neither reviewed the changes or ran tests. Recheck the diff and release suite above. The original probes and report are local build artifacts under `build/interrogate-97f7`. The post-fix binaries under `fixed` were compiled against this revision. Their original finding titles are hard-coded. Check the measured values in the table. These commands require those local artifacts and can briefly open synthetic plugin windows.

```powershell
$probe = 'build/interrogate-97f7/fixed'
& "$probe/1/full.exe"
& "$probe/1/repro_reenable_fault.exe"
& "$probe/1/crash.exe"
& "$probe/1/stress_toggle.exe"
& "$probe/2/repro_serve_deadlock.exe"
foreach ($case in '1','2a','3','4','5') { & "$probe/2/measured.exe" $case }
& "$probe/3/repro_disabled_latency.exe"
```

The synthetic editor probes are outside CTest. Real plugin compatibility with zero-sample parameter delivery and audible transitions on live hardware remain unverified. A worker that cannot drain within 100 ms or exit within the overall 500 ms teardown budget can still lose its latest unsaved edit.

### Follow-up: Independent review fixes and `plugin.worker` CTest

- **`src/plugin/include/plugin/editor.hpp` & `src/plugin/include/plugin/serve.hpp`:** Tracked `lastPacketAt` so `Editor::saveWhenApplied()` only requests a 64-sample standby flush after 50 ms of packet inactivity (preventing silent samples from being injected during live streaming). Extracted `serve()` into `src/plugin/include/plugin/serve.hpp` with a VST3-spec 0-sample pre-reactivation flush (`numInputs = numOutputs = 0`, non-fatal on plugin rejection) and an RAII `Cleanup` guard that runs `editor.shutdown()` and `setActive(false)` even if reactivation throws.
- **`src/engine/include/engine/effect.hpp`:** Updated `Effect::waitRetry()` to wake whenever `run.load() != Run::offline` (not only `!enabled()`), preventing rapid disable → re-enable from leaving a stage stuck in `loading()` through retry backoff. Simplified `finishStart()` to return `bool` so a disable during load transitions directly to `waitWhileDisabled()`.
- **Permanent CTest coverage (`plugin.worker`, `plugin.recovery`):** Added `tests/reliability/worker.cpp` covering reactivation exception unwind + controller detach, split `kLatencyChanged` 0-sample flush, non-fatal 0-sample rejection, live-stream edit + close (no silent injection), and standby edit flush. Added a `waitRetry()` wake check in `tests/reliability/recovery.cpp`.

## 2026-12-28 — VB-Cable latency benchmark

The old five-pulse benchmark slept with both streams running and read one packet per wake. A diagnostic run detected six of ten pulses and showed up to 20 ms of extra delay from capture backlog. Earlier results based on detection time are not directly comparable with the new [submission-to-capture test](testing.md).

The new benchmark keeps streaming between pulses, drains capture packets, and uses the WASAPI timestamp plus the within-packet frame offset. It measures the Windows cable path including queued render frames. It does not measure isolated driver delay or receiving app delivery time.

Local Release verification passed all 13 CTest checks. The hardware-free timing test also passed after adding boundary checks. Three manual runs at the saved 3,072-sample setting detected 90 of 90 pulses. Medians were 97.02, 100.52 and 100.78 ms. Each run had one startup discontinuity, zero later discontinuities and zero timestamp errors. The final run had a P95 of 102.30 ms and 96–576 frames of render padding. A new 7,168-sample baseline is needed to evaluate tuning. No production audio code changed.

### Follow-up: `IAudioClient3` low-latency shared render

Based on the standalone comparison in [wasapi-latency-2026-12-28.md](wasapi-latency-2026-12-28.md) (average run median dropped from `103.45 ms` to `61.37 ms` without locking other apps), `Stream` in `src/platform/include/platform/windows/wasapi.hpp` now tries `IAudioClient3::InitializeSharedAudioStream` at `minPeriod` for the render output when the mix format is 48 kHz stereo 32-bit float (`isStereo48kFloat`), falling back to standard shared WASAPI otherwise. Capture remains in standard shared mode so DSP cadence and worker budget are unchanged.

- **Unverified:** Live microphone + VB-Cable `--probe` and desktop-load continuity with `IAudioClient3` enabled (CPU, underruns, fallback frames, and plugin bypasses).

## 2026-12-30 — v1.0.0 bug handoff fixes

Addressed the 19 items from [v1.0-bug-handoff.md](v1.0-bug-handoff.md) against baseline `828709f`:

- **Config & presets (`src/config/settings.cpp`, `src/config/include/config/settings.hpp`, `src/config/include/config/parameters.hpp`):**
  - Item 4: `parseSettings()` now rejects missing-`chain` objects that contain non-legacy keys (e.g. `input`, `output`, unknown keys), preserving valid `.bak` files for recovery and saving malformed primaries as `.invalid`.
  - Item 8: `validateSession()` rejects case-insensitive VST3 instance ID collisions (`ab` vs `AB`) on Windows.
  - Item 9: `parsePreset()` accepts legacy `vstmic-preset` v1 presets while continuing to export `klasp-preset`.
  - Item 7: `serializePreset()` / `exportPreset()` embed staged `pendingStates` and skip `pendingResets` without committing or creating active snapshots.
  - Item 15: `exportPreset()` enforces the same byte limit (including trailing newline) as `importPreset()` before writing `.tmp` or touching the destination file.
  - Item 17: Shared `limiterLookaheadFrames = 144` constant between `dsp::Limiter` and the UI footer estimate.
- **UI, routing, persistence & preview (`src/ui/routing.hpp`, `src/ui/settings_view.hpp`, `src/ui/main.cpp`, `src/tray/main.cpp`):**
  - Item 1: `Routing::populate()` prefers exact ID match and leaves ambiguous duplicate legacy friendly names unselected in either list order.
  - Item 2: `SettingsView::commitResult()` publishes both input and output shared gains on every successful save before restart.
  - Item 3: Separated disk commit from audio restart (`CommitResult::failed` / `savedRestartFailed` / `ok`). Restart failures preserve committed snapshots and JSON, keep UI consistent with disk, and show **Retry restart**.
  - Item 10: `SettingsView::bind()` tolerates saved feedback-loop routes; `updateSave()` reports the conflict and allows editing to a safe route.
  - Item 11: Added `SettingsView::tickHidden()` so pending edits made right before hiding/minimizing still publish and autosave.
  - Item 12: `resetPluginInstance()` defers snapshot deletions (`pendingResets`) during recovery until explicit approval.
  - Item 17: Footer latency estimate now includes active built-in limiter lookahead frames (30 / 33 / 36 ms for 0 / 1 / 2 active lookahead limiters).
  - Item 19: Latched `previewMode` in `SettingsView` and guarded tray `WM_POWERBROADCAST` / `restartAudioMessage` / menu restart when `preview` is set.
- **Audio & engine (`src/audio/include/audio/buffer.hpp`, `src/engine/include/engine/effect.hpp`, `src/engine/include/engine/chain.hpp`):**
  - Item 5: `Buffer::render()` now updates `dryDelay` only when `mix == fade && ready[read]` (100% wet), preventing repeated audio when limiter lookahead changes during global bypass. (`StageDelay::mix()` kept immediate delay selection after refill to preserve existing recovery transition expectations in `plugin.recovery`.)
  - Item 13: `Effect::waitWhileDisabled()` polls `worker->stateWarning()` and `SignalChain::process()` collects warnings for disabled warm-standby stages.
  - Item 14: Added `Effect::beginStop()` and `SignalChain::~SignalChain()` to signal all workers to stop in parallel before destructor waits.
- **Worker & platform (`src/plugin/include/plugin/editor.hpp`, `src/plugin/include/plugin/serve.hpp`, `src/platform/include/platform/windows/wasapi.hpp`, `src/engine/main.cpp`):**
  - Item 6: `serve()` only clears pending parameters and acknowledges the revision when a 0-sample flush returns `kResultOk`; rejected flushes retain edits for the next normal processing call.
  - Item 18: Replaced Steinberg's ring buffer with a coalescing `ParamTransfer` using `std::try_to_lock` and bounded `pop_back()` transfer into preallocated `ParameterChanges(256)` so edits are not dropped under bursts and audio-thread transfers stay bounded.
  - Item 16: Added `CaptureStats` to `capture()` in `wasapi.hpp` to track startup vs post-startup `AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY` flags and fail hardware probes on post-startup discontinuities.

### Verification

- **Build:** `cmake --build --preset release` — 0 warnings / 0 errors under `/W4 /WX`.
- **CTest:** `ctest --preset release --output-on-failure` — **13/13 passed** in 13.31 s (`audio.buffer`, `audio.cable_latency`, `plugin.recovery`, `plugin.worker`, `engine.chain`, `audio.pipeline`, `ui.settings`, `tray.relaunch`, `audio.status`, `audio.dsp`, `config.settings`, `ipc.client`, `repo.checks`).
- **60-second synthetic soak (`dsp_test.exe --soak 60`):** exit 0; `Packets 6000/6000, DSP >10ms 0, max ms 0.002, fallback frames 0, expired 0, queue loss 0, underruns 0, drops 0, nonfinite samples 0`; `Input wakeups >10ms late 0, max ms 1.4718, DSP queue waits >10ms 0, max ms 0.6285, max submit-to-processed ms 0.6292`.
- **VSTMic → Klasp upgrade coexistence note:** Clean break for v1.0 (`Klasp.json`, `.klasp.json`, new installer GUID and install directory). Legacy `vstmic-preset` v1 files remain importable.
- **Remaining gaps:** Live microphone continuity, real VST3 plugins, hardware reconnection, sleep/resume, and installer upgrade runs remain unverified.

## 2026-12-30 — Post-v0.5.0 Codex review fixes

Reviewed and verified Codex's follow-up fixes on top of `79a1fb7`:

- **Parallel worker shutdown (`src/engine/include/engine/effect.hpp`):** Added a `ReleaseWorker` RAII guard inside `Effect`'s `manager` thread so each worker flushes and closes concurrently once `beginStop()` wakes all managers (`checkConcurrentShutdown` in `tests/reliability/recovery.cpp`).
- **Single-timeline delay transitions (`src/audio/include/audio/delay_tap.hpp`, `buffer.hpp`, `latency.hpp`, `dsp.hpp`, `chain.hpp`):** Replaced discrete delay-tap jumps with `DelayTap` (slewing at ±1/16 sample during speech, snapping immediately in silence) across `Buffer::render`, `StageDelay::mix`, and `Limiter::apply`.
- **Worker parameter delivery (`src/plugin/include/plugin/editor.hpp`, `serve.hpp`):** Incremented `ParamTransfer::submitted` under the lock, deferred latency reactivation until after the next normal block when a 0-sample flush is rejected (`activateAfterBlock`), and drained multiple batches on teardown up to 300 ms (`checkShutdownBurst` in `tests/reliability/worker.cpp`).
- **UI preset import & restart retries (`src/ui/settings_view.hpp`, `rack.hpp`):** Published same-chain preset edits before updating `applied`, skipped rewriting `Klasp.json` on pure restart retries to protect `.bak`, ensured edits after a failed restart still autosave, and added `rack.awaitingRestart` to guard stale slots until the new generation starts.
- **Startup gain attenuation (`src/dsp/include/dsp/gain.hpp`, `transport.hpp`):** Initialized `Gain` from `shared.inputGain` / `shared.outputGain` so frame 0 after a restart honors saved attenuation.
- **Endpoint matching & churn handling (`src/platform/include/platform/windows/devices.hpp`, `routing.hpp`, `src/tray/main.cpp`, `src/engine/main.cpp`):** Unified device selection in `endpointIndex(..., allowName)` with name fallback disabled for managed capture devices, and treated enumeration/property-read failures for the watched endpoint as transient churn (`E_FAIL`).

### Verification

- **Build:** `cmake --build --preset release` — 0 warnings / 0 errors under `/W4 /WX`.
- **CTest:** `ctest --preset release --output-on-failure` — **13/13 passed** in 14.69 s.
- **60-second synthetic soak (`dsp_test.exe --soak 60`):** exit 0; `Packets 6000/6000, DSP >10ms 0, max ms 0.0174, fallback frames 0, expired 0, queue loss 0, underruns 0, drops 0, nonfinite samples 0`; `Input wakeups >10ms late 0, max ms 1.8601, DSP queue waits >10ms 0, max ms 0.6661, max submit-to-processed ms 0.6665`; `DSP ms (p50/p95/p99/p99.9): 0.1 0.1 0.1 0.1`; `Submit to processed ms (p50/p95/p99/p99.9): 0.1 0.1 0.1 0.2`.

## 2026-12-30 — Plugin fault reporting during delay refill

### Review against `08afbdf`

A plugin with 100 ms latency needs ten consecutive 480-frame packets at 48 kHz to refill after a missed request. A successful worker reply used to clear the fault immediately. If every tenth request missed its deadline, listeners heard dry audio indefinitely while the stage usually appeared healthy.

- In `src/audio/include/audio/latency.hpp`, verify that `StageDelay::mix` returns the existing final wet state. The first packet containing the return fade can clear the fault. The sample calculations and refill length are unchanged.
- In `src/engine/include/engine/effect.hpp`, check that an active failure persists through dry replies, disabling clears recovery, and ordinary startup alone does not latch a fault. `SignalChain` uses the result for both the stage and aggregate fault indicators.
- In `src/tray/include/tray/diagnostics.hpp`, “Successful worker replies” counts successful calls, including refill. Bypass reasons still count missed worker calls. Whole-chain dry fallback frames measure transport fallback separately.

### Reproduce offline

Run from the repository root in PowerShell.

```powershell
cmake --preset windows
cmake --build --preset release
ctest --preset release -R '^plugin[.]recovery$' --output-on-failure
ctest --preset release --output-on-failure
```

`checkRefillStatus` in `tests/reliability/recovery.cpp` uses a private mock worker. It feeds 0.75 dry samples and expects 0.25 processed output. Three cycles each force one zero-budget packet followed by nine successful replies. The tenth consecutive reply remains dry. Packet eleven returns processed audio. Check for three bypasses and 42 successful calls including warmup. With only the regression test applied to the baseline, the executable exited 89 on the first refill reply.

### Local verification

- Release build and all 13 CTest tests passed. An additional synthetic chain probe forced a missed deadline at packet 100. The fault remained set through packet 110 and cleared at 111. Repeating the miss every tenth packet kept the fault set through packet 199 despite 190 successful calls out of 200.
- A private copy of `dsp_test.exe --soak 60` used high-pass filtering, two mock 480-frame delay workers and a lookahead limiter. All 6,000 packets completed. Maximum DSP time was 2.899 ms and maximum submission-to-completion time was 2.915 ms. Zero DSP calls over 10 ms, late wakeups over 10 ms, queue waits over 10 ms, worker bypasses, fallback frames, expired frames, queue losses, underruns, drops or nonfinite samples.
- This change preserves dry fallback under overload. It does not shorten refill or change resampling. Hardware, installed plugins and overnight endurance remain unverified in this pass.

### Independent review and remaining checks

Antigravity (Claude Opus 5.5 Medium) passed `plugin.recovery` on the first revision. The final regression also checks ordinary startup and a disable during recovery followed by warm resume with the same worker. Codex reran all 13 tests and repeated `plugin.recovery` three more times successfully. Antigravity reviewed the final code and test diff and found no release blockers.

After a crash the indicator can move from Fault to Loading and back to Fault while the replacement refills. A tray test sampling that interval may report a bypass. The committed regression exercises the effect directly. Automated coverage of the full chain's per-slot fault codes through a crash and restart remains open.

## Clock drift and render cost

30 December 2026. Compared with tag `v0.5.0` (`08afbdf`). All results below are synthetic.

### Audio quality

`audio.buffer` swept 256 fractional positions and frequencies from DC to 20 kHz in 50 Hz steps. Worst absolute gain error was 0.05056 dB through 16 kHz and 0.38576 dB above 16 kHz through 20 kHz. The 16-tap Hamming window met both targets. Linear interpolation at the midpoint loses 3.01 dB at 12 kHz.

Each clock simulation ran for 60 virtual seconds with 480-frame capture and 144- or 480-frame render at 0, ±100 and ±500 ppm. The tests check queue bounds, transport counters and 12 kHz output power. Matched clocks preserved the input tone exactly after startup. Additional runs covered dry bypass and a 960-frame priming target. In the smaller queue, a whole capture packet could slip at 20 seconds and leave exactly one render block. The controller now slows by 0.1% at that boundary. The last few samples may use linear interpolation when lookahead runs out.

### Render benchmark

From a Visual Studio x64 developer PowerShell use the same test source with both header trees. Set `$include` to the revision's `src/audio/include` directory. Run from the repository root with a local build directory.

```powershell
cl /nologo /std:c++20 /O2 /EHsc /MD /DNOMINMAX "/I$include" tests/manual/render_benchmark.cpp /Fobuild/render.obj /Febuild/render.exe
build/render.exe
```

120 virtual seconds per case, no plugins. Times in microseconds cover only the render call including scheduling interruptions. Maxima are observations from one paired run, not real-time guarantees.

| Render case | v0.5.0 mean | New mean | v0.5.0 max | New max |
| --- | ---: | ---: | ---: | ---: |
| 480 frames, matched | 5.212 | 4.814 | 146.1 | 274.5 |
| 144 frames, +500 ppm, processed | 1.512 | 4.541 | 30.6 | 318.9 |
| 144 frames, +500 ppm, bypass | 2.721 | 4.599 | 63.4 | 188.8 |

The processed drift case used about 0.15% of its 3 ms callback period on average, up from 0.05%. The maximum rose to 10.6% of the period. Both versions first emitted audio at frame 960 for 480-frame render and frame 1008 for 144-frame render. Both had zero drops, underruns and unintended fallback. Buffer size grew from 177,696 to 177,736 bytes plus one shared 4,160-byte coefficient table. No dynamic allocation was added to render.

### 60-second synthetic soaks

Compiled the tagged and candidate `dsp_test` sources with MSVC /O2 and ran `dsp_test.exe --soak 60` in isolated directories using the same high-pass filter, two private mock workers with 480 frames of delay each and a lookahead limiter. Each run processed 6,000 packets. The soak uses matched 480-frame callbacks. The separate render benchmark exercises sustained fractional resampling.

| Run | DSP >10 ms | Max DSP ms | Max submit to completion ms | Worker bypasses | Host CPU ms | Peak private bytes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| v0.5.0 first | 0 | 2.264 | 2.282 | 0 | 391 | 3,448,832 |
| Candidate during verification | 1 | 16.683 | 16.696 | 0 | 766 | 3,452,928 |
| v0.5.0 repeat | 1 | 18.899 | 18.916 | 1 | 875 | 3,334,144 |
| Candidate repeat | 0 | 6.952 | 6.970 | 0 | 859 | 3,371,008 |
| Fractional boundary fix | 0 | 8.493 | 8.506 | 0 | 766 | 3,506,176 |
| Final large-packet guard | 0 | 8.249 | 8.265 | 0 | 906 | 3,534,848 |

All runs had zero transport fallback frames, expired frames, queue losses, underruns, drops and nonfinite samples. The baseline repeat exited 2 after one pending worker reply. The earlier candidate exceeded the nominal 16 ms budget once without a bypass. Final DSP p99 was 0.2 ms and p99.9 was 0.8 ms. No final input wakeup or queue wait exceeded 10 ms.

CPU is cumulative host process time at the last 500 ms poll. Peak private memory is the largest sample. Both exclude worker processes. The final host used about 1.51% of one logical CPU versus 0.65–1.46% for the baseline. Scheduling varied between runs. This sample cannot establish a precise CPU regression or a hardware latency guarantee.

### Review and gaps

Codex built Release and passed all 13 tests. Antigravity (Gemini Neon Medium) ran the initial buffer test and reviewed the corrections. Its review prompted integral drift tracking, shared coefficients and guards for fractional playback near an empty queue. The maximum-size regression exited 16 before the final guard. At +1,000 ppm a 2,048-frame callback can advance 2,051 source frames. The guard limits advancement near empty and uses the last available sample directly if necessary. Antigravity found no release blocker on recheck.

Live endpoints, installed VST3s, end-to-end hardware latency and overnight stability remain unverified in this pass.
