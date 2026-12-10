# Architecture

How the engine gets latency down, and where things live in the code.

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

## Source layout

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
