# User guide

The [README](../README.md) covers the basics. This page has the details.

## USB mic + headphones (WASAPI)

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

## ASIO interface
Choose **ASIO**, pick the interface, and set the buffer to *Driver minimum* (raise it to 64 or 128 if you hear crackles).
Turn off the interface's own "Direct Monitor"; otherwise you hear the dry and processed signals together, which sounds phasey.

`M` toggles mute.

## Measuring true latency
Connect a cable from a headphone/line output to an input, select that input, and press **Measure**. The app sends a click and times how long it takes to come back,
including converters, USB, and every buffer.

## Vocal chain + calibration (live singing)

On by default, and it replaces the gate/EQ/compressor/voice boost. Every stage works sample by sample with **0 ms lookahead**:
4th-order HPF (80–100 Hz) → gentle expander (1.6:1, max 10 dB, never a hard gate) → dynamic EQ (mud 200–350 Hz,
sibilance 5.5–8 kHz) → upward + downward leveler → fast peak compressor (both compressors listen through a 140 Hz side-chain HPF)
→ makeup → tanh soft clip above −6 dBFS → −1.0 dBFS instant-attack ceiling (after echo/reverb).

**Calibrate** (its own tab, with the stream running): record 5 s of room noise, 5 s of soft singing and 5 s of your loudest belt,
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
