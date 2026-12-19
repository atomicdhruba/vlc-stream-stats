# Contributing

Contributions, bug reports, and UI/telemetry improvements are welcome!

## Development Setup

1. Install `mingw-w64`, `p7zip-full`, `curl`, and `make` (Linux, macOS, or WSL):
   ```bash
   sudo apt-get install -y gcc-mingw-w64-x86-64 p7zip-full curl make
   ```
2. Download and extract the official VLC 3.0.23 Win64 SDK:
   ```bash
   mkdir -p /tmp/vlc-sdk && cd /tmp/vlc-sdk
   curl -sSL -o vlc-3.0.23-win64.7z https://download.videolan.org/pub/videolan/vlc/3.0.23/win64/vlc-3.0.23-win64.7z
   7z x -y vlc-3.0.23-win64.7z 'vlc-3.0.23/sdk/*'
   ```
3. Build and verify PE imports/exports:
   ```bash
   make clean && make && make check
   ```
   Confirm `make check` outputs only `libvlccore.dll`, `KERNEL32.dll`, `msvcrt.dll`, and `vlc_entry__3_0_0f`.

## Guidelines

- Compile cleanly with `-Wall -Wextra` and zero warnings.
- Keep zero external runtime dependencies (`-static-libgcc`).
- Respect VLC's object lifetime rules (for example, `vlc_list_release()` already releases every object returned by `vlc_list_children()`).
- Never commit compiled `.dll`, `.zip`, or SDK binaries; attach releases via GitHub Actions/Releases.
- Test with both software decoding (`--avcodec-hw=none`) and hardware decoding (`d3d11va`) and verify clean `ExitCode=0`.

## Licensing

By contributing, you agree that your contributions are licensed under the **GNU Lesser General Public License v2.1 or later (`LGPL-2.1-or-later`)**.
