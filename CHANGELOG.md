# Changelog

All notable changes to **VLC Stream Stats** are documented in this file.

## [1.0.1] - 2026-12-19

### Fixed
- **Glass card UI overhaul:** Replaced VLC's per-line `STYLE_BACKGROUND` text boxes (which stripped trailing spaces and left jagged edges and inter-line gaps on bright videos) with a true anti-aliased `VLC_CODEC_YUVA` rounded card featuring a 1px slate border, subtle status-colored top accent bar, uniform padding, and transparent multi-color `Consolas` text layered on top.
- Fixed pixel-exact positioning across all four corners (`Top-Left`, `Top-Right`, `Bottom-Right`, `Bottom-Left`) and video resolutions (720p, 1080p, 4K).

### Changed
- Switched default corner and mode shortcuts from `Ctrl+Alt+P` / `Ctrl+Alt+M` to **`Ctrl+F3`** (cycle corner) and **`Shift+F3`** (Full / Compact mode) so every shortcut avoids Windows Qt5 `Ctrl+Alt+<letter>` / AltGr issues.
- Updated `install.ps1` / `uninstall.ps1` to also unbind and restore `key-set-bookmark3=Ctrl+F3` cleanly and explicitly configure all three `F3`-family shortcuts in `vlcrc`.

## [1.0.0] - 2026-12-19

### Added
- Native 64-bit VLC `3.0.x` C `sub source` OSD plugin (`libstream_stats_plugin.dll`, ABI `vlc_entry__3_0_0f`).
- Multi-color monospace dark card HUD (`Consolas`) with Unicode block sparkline (`▁▂▃▄▅▆▇█`), hairline dividers, and color-coded status, speed, and frame-loss indicators.
- Single-row **Compact Bar** mode alongside the **Full Card** panel.
- Real-time download speed calculated from `read_bytes` deltas plus average/peak speed, total transferred bytes, VLC `input_bitrate` and `demux_bitrate`, packet health (`read`, `err`, `dc`), video codec/resolution/FPS, dropped frame count and percentage, audio codec/kHz/channels/lost buffers, playback state, time/duration (`LIVE` for streams), and parsed host.
- Instant in-VLC keyboard shortcuts:
  - `F3` (backup: `Ctrl+Alt+D`) — toggle overlay ON / OFF
  - `Ctrl+Alt+P` — cycle corner (`Top-Left`, `Top-Right`, `Bottom-Right`, `Bottom-Left`)
  - `Ctrl+Alt+M` — toggle Full Card / Compact Bar mode
- Cross-vout persistent state across seeks, track switches, and fullscreen transitions.
- VLC Preferences integration (`Tools → Preferences → All → Video → Subtitles / OSD → Stream Stats`) for shortcuts, startup visibility, corner, font scaling, colors, opacity, margin, and refresh interval.
- One-click elevated Windows installer (`install.bat` / `install.ps1`) and uninstaller (`uninstall.bat` / `uninstall.ps1`) with automatic 64-bit VLC registry detection, `vlcrc` backup, UTF-8 without BOM writes, and plugin cache regeneration.
- GitHub Actions workflow (`.github/workflows/build.yml`) to cross-compile and verify `libstream_stats_plugin.dll` cleanly against the official VLC `3.0.23` Win64 SDK.
