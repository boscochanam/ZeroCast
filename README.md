<p align="center"><img src="res/icon.png" width="112" alt=""></p>

<h1 align="center">ZeroCast</h1>

<p align="center">
<b>Hear your own voice in your headphones, processed and polished, without the delay.</b><br>
A tiny native Windows app for singing over any music you're already playing.
</p>

<p align="center">
<a href="../../releases/latest"><img src="https://img.shields.io/github/v/release/boscochanam/ZeroCast?color=ff4f8b&label=download"></a>
<img src="https://img.shields.io/badge/Windows-10%20%7C%2011-38bdf8">
<a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-lightgrey"></a>
</p>

<p align="center"><img src="docs/screenshots/perform.png" width="820" alt="The Perform tab while singing: level meters, live pitch graph, mix and reverb controls"></p>

## Why

Windows’ own "Listen to this device" typically adds 50–100 ms of delay. That's enough to throw off your timing when you sing.
This app sends your mic straight to your headphones through its own audio engine, adds a studio-style vocal chain, and leaves
your music player, YouTube and Discord running as normal.

| Setup | Typical round trip |
|---|---|
| ASIO audio interface | **3–6 ms** |
| USB mic + headphones, mic in exclusive mode | **~30 ms** |
| USB mic + headphones, both shared with other apps | ~50 ms |

## Features

<table>
<tr>
<td width="50%" valign="top">

**Live pitch graph.** See the note you're singing and how many cents sharp or flat you are. Breaths and consonants show as gaps.

**Vocal chain with zero lookahead.** High-pass, expander, dynamic EQ, leveler, peak compressor, soft clip and a −1 dBFS ceiling.
Every stage runs sample by sample, so none of them adds delay.

**Reverb and echo**, tuned to sit behind your voice.

**Music level.** Turns other apps down in the Windows mixer so your voice sits on top of the backing track.

</td>
<td width="50%" valign="top"><img src="docs/screenshots/pitch.webp" alt="Live pitch tracking while singing"></td>
</tr>
</table>

### Calibrated to your voice

Record 5 seconds each of room noise, soft singing and your loudest belt. The app sets your Windows mic level, finds the
muddy and sibilant frequencies in your voice, and tunes every stage of the chain to match.

<p align="center"><img src="docs/screenshots/calibrate.png" width="820" alt="Calibrate tab: three recording steps"></p>

### See what every stage is doing

<p align="center"><img src="docs/screenshots/vocal-chain.png" width="820" alt="Vocal Chain tab: live signal flow and an editable EQ curve"></p>

### Built for real setups

A custom WASAPI engine runs a USB mic and separate USB headphones on independent clocks without clicks or drift.
Each device can be exclusive (fastest) or shared (so your music keeps playing). ASIO is supported too, and there's a
built-in loopback test to measure your real round-trip latency.

<p align="center"><img src="docs/screenshots/setup.png" width="820" alt="Setup tab: devices, modes and live stream stats"></p>

## Get started

1. Download **`ZeroCast.exe`** from [Releases](../../releases/latest). It's a single portable file, with no installer.
   Windows SmartScreen may warn you because the exe isn't signed: click *More info → Run anyway*.
2. In **Setup**, pick your mic and headphones. Leave the headphones on *Shared* so your music keeps playing.
3. Press **Start**, then open **Calibrate** and record the three takes.
4. Play a backing track in any app and sing. Use **Music level** if your voice gets buried.

Crackles, a silent mic, ASIO setup and calibration details are all covered in the **[user guide](docs/guide.md)**.

## Build from source

Requires Visual Studio 2019 or later with the C++ workload. CMake is included with it.

```bat
build.bat
```

This produces `build\Release\ZeroCast.exe`, a static exe with no DLLs. The first build downloads RtAudio and Dear ImGui automatically.
The **[architecture notes](docs/architecture.md)** explain how the engine works.

There's also a browser version in [`web/`](web/) that runs the same effects as an AudioWorklet. Browsers can't bypass the Windows mixer,
so expect 30–60 ms.

## License

[MIT](LICENSE). Built with [RtAudio](https://github.com/thestk/rtaudio) and [Dear ImGui](https://github.com/ocornut/imgui).
ASIO is a trademark of Steinberg Media Technologies GmbH.
