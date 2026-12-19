# VLC Stream Stats

[![Build Win64 Plugin](https://github.com/atomicdhruba/vlc-stream-stats/actions/workflows/build.yml/badge.svg)](https://github.com/atomicdhruba/vlc-stream-stats/actions/workflows/build.yml)
[![License: LGPL-2.1-or-later](https://img.shields.io/badge/License-LGPL--2.1--or--later-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows%2064--bit-0078D6.svg)](#installation)
[![VLC](https://img.shields.io/badge/VLC-3.0.x%20(64--bit)-FF8800.svg)](#compatibility)

A lightweight native **C `sub source` plugin** (`libstream_stats_plugin.dll`, ~58 KB) for **VLC 3.0.x (64-bit Windows)** that renders a clean, toggleable, multi-color **"Stats for Nerds"** overlay directly inside VLC's video pipeline.

- **Native lifecycle:** Loads automatically with VLC and closes cleanly with VLC — no helper daemon, HTTP interface, or Lua script.
- **Zero extra runtime DLLs:** Links only against `libvlccore.dll`, `KERNEL32.dll`, and `msvcrt.dll`.
- **In-VLC keyboard shortcuts:** Works in both windowed and fullscreen playback (unlike Lua extensions, where `key-pressed` callbacks were removed in VLC 2.1+).
- **Minimal overhead:** Emits no subpictures and performs zero polling when hidden.

```text
  STREAM STATS [HTTPS]                      ● PLAY
  ────────────────────────────────────────────────
  Speed    12.48 Mbps (1.56 MB/s)
  Trend    ▁▁▂▃▄▆▇█▆▅▆▇██▆▅▄▃▂▃
  Avg/Pk   8.40 Mbps / 14.22 Mbps  (142.3 MB)
  Bitrate  In 9.20 Mbps · Dmx 8.90 Mbps
  Packets  18420 read · 0 err · 0 dc
  ────────────────────────────────────────────────
  Video    H264 · 1920x1080 @ 30.00 fps
  Frames   2408 disp · 0 lost (0.00%)
  Audio    AAC · 48 kHz · 2ch · 0 lost
  Source   stream.example.com · 01:23/10:00
  ────────────────────────────────────────────────
  F3 Hide · Ctrl+F3 Pos · Shift+F3 Mode
```

**Compact Bar Mode (`Shift+F3`):**

```text
  ● PLAY  12.48 Mbps  ▁▂▃▄▆▇█▆▅▆▇██▆▅▄▃▂▃  1920x1080@30  0 lost
```

## Features

- **Real-time speed & sparkline:** Live throughput calculated from `read_bytes` deltas (`Mbps` & `MB/s` or `kbps` & `KB/s`), rolling average, peak rate, total bytes read, and a 20-sample Unicode block sparkline (`▁▂▃▄▅▆▇█`).
- **Stream & container diagnostics:** VLC `input_bitrate`, `demux_bitrate`, packet counts, corrupted packets, and discontinuities.
- **Decoder & playback telemetry:** Shortened codec names (`H264`, `HEVC`, `AV1`, `VP9`, `AAC`, `OPUS`, etc.), resolution, FPS, displayed/dropped video frames with color-coded drop percentage, audio sample rate (`kHz`), channels, lost audio buffers, state (`PLAY` / `PAUSE` / `OPEN` / `ERR`), host, and elapsed/total time (`LIVE` for live streams).
- **Persistent state:** Toggle state, corner, and mode persist across seeks, track switches, and fullscreen transitions.
- **Hardware & software decoding:** Tested with both `d3d11va` and `--avcodec-hw=none`.

## Default Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `F3` *(backup: `Ctrl+Alt+D`)* | Toggle overlay **ON / OFF** |
| `Ctrl+F3` | Cycle corner (`Top-Left` → `Top-Right` → `Bottom-Right` → `Bottom-Left`) |
| `Shift+F3` | Toggle **Full Card** / **Compact Bar** mode |

> **Why `F3` / `Ctrl+F3` / `Shift+F3`?** On Windows Qt5 (VLC 3.0), `Ctrl+Alt+<letter>` combinations (like `Ctrl+Alt+D` / `Ctrl+Alt+M`) can be swallowed or mangled into ASCII control chars or AltGr sequences on some keyboard layouts. Function-key shortcuts work reliably everywhere; the installer unbinds VLC's default `key-play-bookmark3=F3` and `key-set-bookmark3=Ctrl+F3` so there are no conflicts, and `uninstall.bat` restores both.

## Installation

1. Download **`vlc-stream-stats-v1.0.1-win64-vlc3.0.23.zip`** from the [Releases](https://github.com/atomicdhruba/vlc-stream-stats/releases) page (verify against `SHA256SUMS.txt` if desired) and extract it to a folder.
2. **Close VLC completely.**
3. Double-click **`install.bat`** (requests Administrator permission to install into your 64-bit VLC `plugins\spu\` directory).
   - Auto-detects 64-bit VLC from the registry (verifies PE architecture `0x8664`).
   - Copies `libstream_stats_plugin.dll` to `<VLC>\plugins\spu\`.
   - Rebuilds VLC's `plugins.dat` cache via `vlc-cache-gen.exe`.
   - Backs up `%APPDATA%\vlc\vlcrc` to `vlcrc.stream_stats.bak` and writes clean UTF-8 (no BOM).
   - Appends `stream_stats` to `sub-source` (preserving any other overlays), unbinds `key-play-bookmark3` & `key-set-bookmark3`, and sets `F3` / `Ctrl+F3` / `Shift+F3`.
4. Open VLC normally, **play any video or stream**, and press **`F3`**.

> **Note:** VLC only activates `sub source` overlays once video playback starts.

## Uninstall

1. Close VLC completely.
2. Double-click **`uninstall.bat`** — removes `libstream_stats_plugin.dll`, rebuilds `plugins.dat`, removes `stream_stats` from `sub-source`, and restores `#key-play-bookmark3=F3` and `#key-set-bookmark3=Ctrl+F3`.

## Customization

Open **VLC → Tools → Preferences** → select **All** (bottom-left) → **Video → Subtitles / OSD → Stream Stats** to configure:

- Primary toggle, backup toggle, corner-cycle, and compact-mode hotkeys (also listed under **Hotkeys**)
- Start visible on launch / start in compact mode
- Default corner (`Top-Left`, `Top-Right`, `Bottom-Right`, `Bottom-Left`)
- Refresh interval (`100–5000 ms`, default `500 ms`)
- Corner margin (`px`), fixed font size (`0` = auto-scale with video height), relative font scale
- Foreground text color, background color, and background opacity (`0–255`)

## Compatibility

- **Supported:** VLC `3.0.x` **64-bit** on Windows (`vlc_entry__3_0_0f`, built and verified against VLC `3.0.23`).
- **Not supported:** 32-bit VLC or VLC `4.0` (recompile against the VLC `4.0` SDK when released).

## Building From Source

Requires `x86_64-w64-mingw32-gcc`, `make`, `curl`, and `7z` (Linux, macOS, or WSL):

```bash
mkdir -p /tmp/vlc-sdk && cd /tmp/vlc-sdk
curl -sSL -o vlc-3.0.23-win64.7z \
  https://download.videolan.org/pub/videolan/vlc/3.0.23/win64/vlc-3.0.23-win64.7z
7z x -y vlc-3.0.23-win64.7z 'vlc-3.0.23/sdk/*' >/dev/null

cd /path/to/vlc-stream-stats
make clean && make && make check
```

See [CONTRIBUTING.md](CONTRIBUTING.md) and [CHANGELOG.md](CHANGELOG.md) for details.

## License

Licensed under the [GNU Lesser General Public License v2.1 or later](LICENSE) (`LGPL-2.1-or-later`).
