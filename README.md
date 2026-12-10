<p align="center"><img src="res/icon.png" width="128" alt="Low Latency Karaoke icon"></p>

<h1 align="center">Low Latency Karaoke</h1>

<p align="center">
Mic → vocal chain → headphones on Windows, with as little delay as the hardware allows.<br>
<a href="../../releases/latest"><b>Download the latest release</b></a> · single portable exe, no installer, no DLLs
</p>

<p align="center">
<a href="../../releases/latest"><img src="https://img.shields.io/github/v/release/boscochanam/ZeroLag-Karaoke"></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue"></a>
<img src="https://img.shields.io/badge/platform-Windows%2010%2F11-0078D6">
</p>

## Features

- **Native WASAPI exclusive-mode engine** with drift-compensating FIFO across two USB devices (~10–30 ms round trip)
- **ASIO** support for audio interfaces (~3–6 ms)
- **Zero-lookahead vocal chain**: HPF, expander, dynamic EQ, leveler, compressor, soft clip, ceiling, plus echo and reverb
- **One-click calibration** of mic level and chain from 15 s of your own voice and room
- **Music level**: ducks other apps (your backing track) in the Windows mixer so your voice sits on top
- **Live pitch graph** with note lanes and ±cents readout
- **Built-in latency measurement** via loopback cable
- Browser version (`web/`) with the same effects chain

## Quick start

1. Download `LowLatencyKaraoke.exe` from [Releases](../../releases/latest) and run it. Windows SmartScreen may warn
   because the exe is unsigned: *More info → Run anyway*.
2. Pick your mic and headphones, press **Start**, then **Calibrate**.
3. Play your backing track in any app and sing.

Three ways to drive the audio:

| Driver | Use when | Typical round trip |
|---|---|---|
| **WASAPI Low Latency** (default, native) | Separate USB mic + headphones (e.g. HyperX SoloCast + USB-C adapter), onboard audio | ~10–55 ms depending on per-device mode (see below) |
| **ASIO** (via RtAudio) | A real audio interface with its own ASIO driver | ~3–6 ms |
| WASAPI Shared (via RtAudio) | Fallback when exclusive mode isn't possible | ~25–40 ms |

## Build from source

Requires Visual Studio 2019+ (C++ workload or Build Tools). CMake comes bundled with it.

```bat
build.bat
```

The output is `build\Release\LowLatencyKaraoke.exe`, a single static exe with no DLLs. RtAudio and Dear ImGui are downloaded automatically on the first configure.

## Use (USB mic + headphones)

Each device has a mode:

| Mode | What it does |
|---|---|
| **Auto** (mic default) | Exclusive if the device is free (lowest latency); shared if another app such as Discord is using it |
| **Shared** (headphones default) | Mixed by Windows alongside other apps, so **your music/backing track keeps playing** |
| **Exclusive only** | Fastest, but locks out every other app on that device. Exclusive headphones mute your music. |

Typical round trip: mic exclusive + headphones shared ≈ 30 ms. Both shared ≈ 50 ms. Windows can't let one app take
a device another app is holding, so with Discord on the mic, the mic runs shared. For the lowest latency, switch Discord's
input to another device (Settings → Voice & Video) or quit it while singing.

1. Optional, for exclusive mic: Win+R → `mmsys.cpl` → *Recording* → your mic → Properties → Advanced → tick
   **Allow applications to take exclusive control**. Devices with this turned off show **[exclusive mode disabled in Windows]**.
2. **Driver:** WASAPI Low Latency. Pick the **Mic input** and **Headphones**, then press **Start**. The status line shows
   which mode each device actually got.
3. If a red message says the mic isn't delivering audio, set **Mic mode** to Shared. Some USB mics accept exclusive
   mode but never send data.
4. Set **Mic gain** so the Mic meter peaks around -12 dB, then set the headphone volume.
5. **Jitter buffer:** leave it at 1 ms. If you hear crackles, raise it. The engine also adds margin by itself after
   an underrun (shown as "auto +X ms") and slowly gives it back once things are stable.

### Use (ASIO interface)
Choose **ASIO**, pick the interface, and set the buffer to *Driver minimum* (raise it to 64 or 128 if you hear crackles).
Turn off the interface's own "Direct Monitor"; otherwise you hear the dry and processed signals together, which sounds phasey.

`M` toggles mute.

### Measuring true latency
Connect a cable from a headphone/line output to an input, select that input, and press **Measure**. The app sends a click and times how long it takes to come back,
including converters, USB, and every buffer.

## Vocal chain + calibration (live singing)

On by default, and it replaces the gate/EQ/compressor/voice boost. Every stage works sample by sample with **0 ms lookahead**:
4th-order HPF (80–100 Hz) → gentle expander (1.6:1, max 10 dB, never a hard gate) → dynamic EQ (mud 200–350 Hz,
sibilance 5.5–8 kHz) → upward + downward leveler → fast peak compressor (both compressors listen through a 140 Hz side-chain HPF)
→ makeup → tanh soft clip above −6 dBFS → −1.0 dBFS instant-attack ceiling (after echo/reverb).

**Calibrate** (right column, with the stream running): record 5 s of room noise, 5 s of soft singing and 5 s of your loudest belt,
then press *Analyze and apply*. Calibration then does four things:
- sets the Windows mic level (Core Audio) so the belt peaks at −6 to −3 dBFS raw
- measures the noise floor, RMS and peaks
- finds your mud and sibilance peaks by FFT
- derives every chain parameter from those numbers

The preset is saved as `vocal_preset.ini` next to the exe. The app also warns when:
- the mic format isn't 48 kHz / 24-bit
- Windows enhancements are on
- something (such as Discord's auto input sensitivity or AGC) moves the mic level after calibration

**Voice too quiet against the music?** Calibration aims your belt at about −10 dBFS RMS, close to a mastered track.
After that, use **Music level**, which turns other apps down in the Windows per-app mixer, and raise the Windows
volume. This lifts your voice without the track getting louder. **Voice level** goes up to +18 dB, and the −1 dBFS
ceiling still holds. Other apps' volumes come back when Music level is at 100 % or the app closes. If the app crashes,
reset them in the Windows volume mixer.

**Latency floor with a SoloCast:** its USB driver fixes the shared-mode engine period at 10 ms (IAudioClient3 reports
min = max), so the mic can only go lower in exclusive mode, which isn't possible while Discord holds it. The headphone adapter
allows 7 ms. The status line shows each driver's minimum.

## How the exclusive engine works

- Each device is opened in **exclusive, event-driven mode at its minimum period** (usually 3 ms). This skips
  the Windows audio engine and its ~10 ms mixing period entirely.
- One **MMCSS "Pro Audio"** thread at critical priority services both devices.
- The mic and headphones run on **independent clocks**, so captured audio goes through a small FIFO. The FIFO is read
  at a fractional rate trimmed by a PI controller on the FIFO fill level. This absorbs clock drift (typically tens of ppm)
  without clicks, and also converts between sample rates when the devices differ (e.g. 44.1 → 48 kHz).
- The FIFO target is about half a capture period plus a render period plus your jitter setting. If a device delivers in bursts, the
  adaptive margin grows until underruns stop.
- Effects run at the headphone rate, right before writing the output buffer.

## Design notes (why it's fast)

- **Real-time safe audio thread.** It never allocates, locks, logs, or makes blocking syscalls. UI → audio parameters
  are relaxed atomics read once per block. Audio → UI meters are atomics too.
- **FTZ/DAZ** are set for each block, so decaying reverb tails never hit slow denormals.
- **Cheap DSP.** Biquad EQ, a peak gate and compressor, an interpolated echo, and Freeverb. Measured at about 1–2% of a 3 ms period.
- **Process tuning:** `HIGH_PRIORITY_CLASS` and opting out of Windows 11 EcoQoS throttling.
- The UI renders with vsync and sleeps while minimized or occluded.

## If you get dropouts

- Windows power plan: **High/Ultimate performance**. Disable *USB selective suspend*.
- Plug the USB devices straight into the PC, not through a hub.
- Run [LatencyMon](https://www.resplendence.com/latencymon) to find drivers with high DPC latency (Wi-Fi, Bluetooth, GPU).
- Avoid Bluetooth headphones. They add 100–250 ms that no software can remove.

## Web version (`web/index.html`)

The same effects chain runs in the browser as an AudioWorklet. Nothing to install: serve the folder and open it in Chrome or Edge.

```bash
python -m http.server 8642 --directory web
```

Then open http://localhost:8642 (microphone access needs `localhost` or https). Browsers only use Windows' shared
mode, so expect roughly 30–60 ms. Use **Measure** to compare against the native app on your machine.

## Roadmap

- Karaoke scoring against song melodies (e.g. UltraStar-format note files)
- Effect presets (*Dry*, *Studio*, *Hall*, *Stadium*)
- Same visual style for the native and web versions

## Layout

```
src/Dsp.h               effect building blocks (allocation-free, header-only)
src/WasapiExclusive.*   native exclusive-mode duplex: two devices, drift-compensating FIFO
src/AudioEngine.*       driver selection, effect chain, latency test (RtAudio for ASIO/shared)
src/VocalChain.h        zero-lookahead vocal chain
src/Calibration.*       voice/room calibration and preset file
src/MusicLevel.*        per-app volume ducking via the Windows mixer
src/main.cpp            Win32 + DX11 window and render loop
src/ui/                 Dear ImGui theme, widgets, views and pitch graph
res/                    icon and version resource (tools/make_icon.py regenerates the icon)
web/                    browser version
```

## License

[MIT](LICENSE). Uses [RtAudio](https://github.com/thestk/rtaudio) and [Dear ImGui](https://github.com/ocornut/imgui) (both MIT).
ASIO is a trademark of Steinberg Media Technologies GmbH.
