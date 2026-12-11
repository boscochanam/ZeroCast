"""Records the README pitch-graph clip (docs/screenshots/pitch.webp) at 60 fps.

Start ZeroCast, press Start, switch the graph to Pitch, then run:
    python tools/record_pitch.py [--seconds 10] [--countdown 3]
Sing when the countdown ends. Needs ffmpeg (with ddagrab) on PATH.

The window is resized to the 1040x640 layout the other screenshots use and moved onto the
primary monitor, then the Metering panel is captured with Desktop Duplication (true 60 fps;
gdigrab drops frames). The output is animated WebP because GIF frame delays are whole
centiseconds and browsers clamp anything under 2 cs, so a GIF can't play at 60 fps.
"""
import argparse
import ctypes
import ctypes.wintypes as wt
import subprocess
import sys
import tempfile
import time
from pathlib import Path

CLIENT_W, CLIENT_H = 1040, 640          # layout of docs/screenshots/*.png (at 96 dpi)
PANEL = (12, 135, 500, 494)             # Metering panel: x, y, w, h in that layout
OUT_W = 500                             # README column width

user32 = ctypes.windll.user32
user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # per-monitor v2: real pixels


def find_window():
    hwnd = user32.FindWindowW("ZeroCast", "ZeroCast")
    if not hwnd:
        sys.exit("ZeroCast isn't running. Start it, press Start and switch the graph to Pitch.")
    return hwnd


def place(hwnd):
    """Puts the window on the primary monitor with a CLIENT_W x CLIENT_H client area (scaled by dpi).
    Returns (scale, client origin on screen, original window rect)."""
    orig = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(orig))
    user32.ShowWindow(hwnd, 9)  # SW_RESTORE
    dpi = user32.GetDpiForWindow(hwnd)
    style, exstyle = user32.GetWindowLongW(hwnd, -16), user32.GetWindowLongW(hwnd, -20)
    r = wt.RECT(0, 0, round(CLIENT_W * dpi / 96), round(CLIENT_H * dpi / 96))
    user32.AdjustWindowRectExForDpi(ctypes.byref(r), style, False, exstyle, dpi)
    user32.SetWindowPos(hwnd, 0, 40, 40, r.right - r.left, r.bottom - r.top, 0x0004)  # SWP_NOZORDER
    user32.SetForegroundWindow(hwnd)
    time.sleep(0.3)
    dpi = user32.GetDpiForWindow(hwnd)  # may change if the window crossed monitors
    origin = wt.POINT(0, 0)
    user32.ClientToScreen(hwnd, ctypes.byref(origin))
    return dpi / 96, (origin.x, origin.y), orig


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--seconds", type=float, default=10)
    ap.add_argument("--countdown", type=int, default=3)
    ap.add_argument("--out", default=str(Path(__file__).resolve().parent.parent / "docs/screenshots/pitch.webp"))
    a = ap.parse_args()

    hwnd = find_window()
    s, (cx, cy), orig = place(hwnd)
    x, y, w, h = (round(v * s) for v in PANEL)
    w, h = w - w % 2, h - h % 2
    raw = Path(tempfile.gettempdir()) / "zerocast_pitch_raw.mkv"

    for i in range(a.countdown, 0, -1):
        print(f"Recording in {i}...", flush=True)
        time.sleep(1)
    print(f"Recording {a.seconds:g} s at 60 fps. Sing!", flush=True)
    grab = (f"ddagrab=output_idx=0:framerate=60:draw_mouse=0:"
            f"offset_x={cx + x}:offset_y={cy + y}:video_size={w}x{h},hwdownload,format=bgra")
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", grab, "-t", str(a.seconds),
                    "-c:v", "libx264rgb", "-crf", "0", "-preset", "ultrafast", str(raw)], check=True)
    user32.SetWindowPos(hwnd, 0, orig.left, orig.top, orig.right - orig.left, orig.bottom - orig.top, 0x0004)

    print("Encoding WebP...", flush=True)
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(raw),
                    "-vf", f"fps=60,scale={OUT_W}:-2:flags=lanczos",
                    "-c:v", "libwebp_anim", "-quality", "75", "-compression_level", "4", "-loop", "0",
                    a.out], check=True)
    print(f"Wrote {a.out} ({Path(a.out).stat().st_size / 1e6:.1f} MB). Lossless master: {raw}")


if __name__ == "__main__":
    main()
