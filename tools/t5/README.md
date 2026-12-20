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
IPv4 connection options. Its Multiplayer LAN panel can host a selected map and game type directly
with `T5Jool-MP`, and displays the detected outgoing LAN IPv4 with a copyable
`+connect <IP>:3074` command for Android clients. The selected MP map and mode are also persisted.
For Campaign/Zombies, the launcher can enable two-controller split-screen and select which
controller slot is used by Player 2; both settings persist in the launcher configuration and are
not applied to Multiplayer.
Settings are saved in `~/.config/t5jool_launcher.json`; the launcher
maintains `dxvk.conf` in the game directory for shader compilation and frame latency. Its update
action rebases the current branch with `git pull --rebase origin main` before running
`tools/t5/build_linux.sh`. It requires Tkinter, `xdg-open` and a running systemd user manager; the
build action uses `DXVK_NATIVE_PREFIX` from the environment or
`/home/xnmasterxn/dxvk-native-master/usr`.

The launcher reads the active `players/config.cfg` or `players/config_mp.cfg` on startup and when
switching modes. Changes made in the launcher are written to both files while unrelated lines are
preserved; the in-game custom graphics profile leaves texture, shadow and antialiasing dvars alone.
With fullscreen enabled and an explicit resolution, both config files and launch arguments receive
the custom mode, and the launcher sends F11 once after detecting the newly started game window if it
is not already fullscreen. The compact interface uses **Jugar**, **Red LAN** and **Avanzado** tabs,
with launch/update/folder actions kept in the bottom bar.

The resolution field accepts the listed modes or a custom `WIDTHxHEIGHT` value. Choosing
`Nativa del juego (config.cfg)` leaves resolution and fullscreen under the game's own configuration.
Graphics presets include low, balanced, high, extra and in-game custom settings.
The **Avanzado** tab also selects English voices with Spanish text or the original Spanish voices.
The launcher organizes English archives from `main/` into `voice_packs/en/`, copies available
original Spanish archives from `~/respaldo_voces_es/` into `voice_packs/es/`, and switches the
selected archives in `main/` using symbolic links. Existing regular archives are backed up before
replacement; conflicting files are kept and reported instead of overwritten.

On Linux and Android Multiplayer, the D-pad and left stick navigate open menus, A confirms, and B
backs out. This menu-only routing is gated by the UI catcher, so controller input continues to
control the player normally after the menu closes.

The **Calibrar gráficos automáticamente** action runs seven Zombies/Kino der Toten tests at
different resolutions and quality presets. It uses MangoHud's hidden CSV logging when available;
otherwise it estimates repaint activity through XDamage without an overlay. XDamage is an
approximation, not a hardware presentation counter. The average and minimum results, method and
recommendation are recorded in `~/.config/t5jool_benchmark.log`. The launcher applies the highest
resolution and quality combination with an average of at least 45 FPS, then sets the play limit to
60 FPS. The game window is closed between runs, so close any existing T5Jool instance and save your
game before starting calibration. Calibration requires an active X11 session and the XDamage
runtime extension; MangoHud is optional.
