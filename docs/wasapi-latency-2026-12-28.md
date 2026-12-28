# VB-Cable latency measurements · 28 December 2026

**Low-latency shared rendering reduced the average of two run medians from 103.45 to 61.37 ms on this machine.** Both runs used ordinary shared capture. Exclusive rendering reduced the same measure to 32.53 ms, but reserves the playback endpoint for one application.

These are standalone Windows hardware tests with synthetic pulses. They cover one passage through VB-Cable, from render submission to the timestamp of the returning capture sample. They include queued render frames and Windows audio processing. They exclude the physical microphone, VSTMic queue, plugins and delivery to a receiving application. No VSTMic feature or default changed in this experiment.

## Four WASAPI modes

The test used VB-Cable driver 3.3.1.7, stereo at 48 kHz, and a saved internal latency of 1,536 samples. VSTMic was closed. Each invocation opened fresh streams and sent 30 pulses. The first pass ran modes 0 through 3 and the second reversed the order.

| Mode | Render period | Capture period | Median, pass 1 (ms) | Median, pass 2 (ms) | P95, pass 1 (ms) | P95, pass 2 (ms) |
|---|---|---|---:|---:|---:|---:|
| 0 | Shared 10 ms | Shared 10 ms | 94.64 | 112.26 | 95.11 | 112.98 |
| 1 | Shared 2.67 ms | Shared 10 ms | 59.75 | 62.98 | 60.75 | 63.78 |
| 2 | Exclusive 2 ms | Shared 10 ms | 33.99 | 31.07 | 34.98 | 31.91 |
| 3 | Exclusive 2 ms | Exclusive 3 ms | 12.15 | 12.04 | 12.86 | 12.94 |

All 240 pulses returned. There were zero timestamp errors and zero midstream capture discontinuities. Each shared capture run flagged its first packet. Neither exclusive capture run did. The figures above summarize each run separately. The averages in the introduction use unrounded run medians.

### What changed between modes

- **Mode 0** used the default shared stream with float samples and automatic format conversion. Both endpoint buffers held 1,056 frames.
- **Mode 1** used the mix format and requested the minimum shared render period through `IAudioClient3::InitializeSharedAudioStream`. The current period query confirmed 128 frames. Render capacity fell to 280 frames and padding at submission was 152 frames. Shared capture still used 480-frame periods and a 1,056-frame buffer.
- **Modes 2 and 3** used event-driven exclusive streams with 16-bit stereo PCM in `WAVEFORMATEXTENSIBLE` on each exclusive endpoint. Render capacity was 96 frames. Mode 3 also took exclusive control of capture with a 144-frame buffer. Only the diagnostic program controlled both ends. VSTMic cannot choose the capture mode used by another app.

The shared-mode difference was about 42 ms, larger than the 7.33 ms change in render period. The experiment changed stream initialization and buffering together. It cannot attribute the entire gain to one setting or separate Windows latency from driver latency.

## Earlier shared-mode controls

These runs used the corrected [30-pulse benchmark](testing.md) introduced in `1b8d3a6`. Each row contains three separate run medians. The [earlier five-pulse results](reliability.md) used application detection time and are unsuitable for comparison.

| Saved cable latency (samples) | VSTMic | Run medians (ms) | Valid pulses |
|---:|---|---|---:|
| 7,168 | Muted | 99.97, 103.47, 99.68 | 90/90 |
| 3,072 | Muted | 97.02, 100.52, 100.78 | 90/90 |
| 1,536 | Muted | 101.51, 103.55, 98.24 | 90/90 |
| 1,536 | Closed, before reboot | 95.72, 97.82, 93.85 | 90/90 |
| 1,536 | Closed, after reboot | 94.28, 103.36, 98.82 | 90/90 |

Reducing the saved cable setting alone produced no consistent improvement under default shared rendering. These tests did not compare other cable settings under modes 1–3.

**Separate ASIO check.** Synchronous Audio Router created a recording endpoint with the Steinberg built-in ASIO driver at 48 kHz and 480 frames. Reset requests and stopped callbacks prevented a usable latency measurement. The Steinberg-only control kept ticking. There is no ASIO latency result to rank against WASAPI.

## Reproduction and follow-up

Close calls and mute other cable senders. Exclusive tests temporarily reserve endpoints. From the repository root in PowerShell, run the tracked baseline with `build/windows/bin/Release/cable_test.exe --latency`. The four-mode experiment used a separate local probe adapted from that benchmark. Its source and binary are in the ignored build directory and are unavailable in a clean checkout. The following commands replay the experiment where the probe remains available.

```powershell
$probe = '.\build\cable-investigation\modes.exe'
foreach ($mode in 0,1,2,3,3,2,1,0) {
    Write-Output "Mode $mode"
    & $probe $mode
    if ($LASTEXITCODE -ne 0) { throw "Invalid run for mode $mode" }
}
```

For an independent comparison, use 1 ms pulses at amplitude 0.02 after 200 ms of silence per trial. Keep both streams running. Subtract the QPC time immediately before render submission from the capture packet's WASAPI timestamp plus the detected frame offset at 48 kHz. Include render padding. Report the nearest-rank P95 and the midpoint of the two central samples for the median.

**Open question for a future VSTMic experiment.** Can mode 1 retain the improvement with the existing DSP budget and dry fallback? A 128-frame period requests about 375 render wakeups per second versus 100 at 480 frames. Check CPU use, render underruns, fallback frames, plugin bypasses and recovery under load. Also test concurrent clients, actual receiving applications and devices that reject the requested period. The short pulse runs provide no evidence of sustained reliability or audible transition quality.
