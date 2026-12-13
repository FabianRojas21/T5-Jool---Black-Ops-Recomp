# T5Jool on the OpenBLOPS-NX base

T5Jool 0.10 runs on [OpenBLOPS-NX](https://github.com/HDErick/OpenBLOPS-NX) (GPL-3.0): Campaign,
Zombies and Multiplayer, with a native 64-bit engine that loads zones converted once to the
64-bit layout (`.kbz`). T5Jool adds Linux and Android on top of it.

## Layout

| Folder | What |
|---|---|
| `src/nx` | the Switch layer. Its portable half (Win32 over POSIX, sockets, sound mixer, the D3D9 bridge) is shared with Linux and Android |
| `src/t5` | T5Jool: entry point, SDL windows / input / audio output, `horizon/switch.h` (the few libnx primitives the shared files use, on POSIX) |
| `cmake/t5jool.cmake` | the Linux / Android build |
| `tools/t5` | build and zone conversion scripts |

`T5_POSIX` marks the engine code that differs from the Switch build (mouse and keyboard, vsync).

## Linux

```sh
tools/t5/build_linux.sh                       # T5Jool, T5Jool-MP, the zone converter
tools/t5/convert_zones.sh ~/Games/BlackOps    # once: zone/*.ff -> kbz/*.kbz
build-linux-sp/T5Jool --t5-home=$HOME/Games/BlackOps      # Campaign and Zombies
build-linux-mp/T5Jool-MP --t5-home=$HOME/Games/BlackOps   # Multiplayer
```

Needs clang, cmake, ninja, SDL2, FFmpeg (libavcodec, libavutil, libswresample), zstd, zlib and
DXVK-native (`DXVK_NATIVE_PREFIX`, or the one from the T5Jool 0.8 build).

The optional dark Tk launcher is available with `python3 tools/t5/launcher_linux.py`. It uses
`~/Games/BlackOps` for game files and does not require mounting the original NTFS partition. It
exposes game mode, resolution, fullscreen, FPS, FOV, mod, graphics quality, memory limit and direct
IPv4 connection options. Settings are saved in `~/.config/t5jool_launcher.json`; the launcher
maintains `dxvk.conf` in the game directory for shader compilation and frame latency. Its update
action rebases the current branch with `git pull --rebase origin main` before running
`tools/t5/build_linux.sh`. It requires Tkinter, `xdg-open` and a running systemd user manager; the
build action uses `DXVK_NATIVE_PREFIX` from the environment or
`/home/xnmasterxn/dxvk-native-master/usr`.
