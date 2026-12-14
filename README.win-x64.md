# DOOM for Windows x64

A port of id Software's `linuxdoom-1.10` source release to 64-bit Windows, using SDL2 for video, input and sound effects. Music plays through the Windows MIDI synthesizer, or through SDL2_mixer and FluidSynth when a SoundFont is set.

## Install the build tools (MSYS2)
1. Install MSYS2 from https://www.msys2.org into the default `C:\msys64`.
2. Open **MSYS2 UCRT64** from the Start menu. It must be the UCRT64 entry.
3. Update until it reports nothing left to do:
   ```
   pacman -Syu
   ```
4. Install the compiler, build tools, SDL2 and SDL2_mixer:
   ```
   pacman -S --needed base-devel mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-SDL2_mixer
   ```
   SDL2_mixer brings in SDL2 as **sdl2-compat**, the SDL2 API running on SDL3. That is expected.

## Build
In the MSYS2 UCRT64 shell, from the repository root:
```
./build-win-x64.sh
```
This builds `linuxdoom-1.10/doom.exe` and copies the DLLs it needs (SDL2, SDL3, SDL2_mixer and their libraries) next to it. Extra arguments go to `make`, for example `./build-win-x64.sh clean`.

## Game data
The engine needs an IWAD from a copy of the game you own. Copy it into `linuxdoom-1.10/`. The engine decides which game to run **from the file name**:

| File name | Game |
|---|---|
| `doomu.wad` | The Ultimate DOOM (4 episodes) |
| `doom.wad` | DOOM, registered (3 episodes) |
| `doom1.wad` | DOOM shareware |
| `doom2.wad` | DOOM II |
| `plutonia.wad`, `tnt.wad` | Final DOOM |

Use the original v1.9 IWADs. The WADs from the 2019 and later re-releases have not been tested. For Ultimate DOOM, name the file `doomu.wad`: as `doom.wad` it runs in registered mode and stops with "HELP2 not found".

## Run
```
cd linuxdoom-1.10
.\doom.exe
```

| Option | Effect |
|---|---|
| `-iwad file` | The game data to play, for example `-iwad C:\DOOM\tnt.wad`. Without it, the game looks in `DOOMWADDIR` or the current folder for `doom2.wad`, `plutonia.wad`, `tnt.wad`, `doomu.wad`, `doom.wad` or `doom1.wad`, in that order |
| `-warp E M` | Start at episode E, map M (DOOM). For DOOM II: `-warp M` |
| `-skill N` | Difficulty 1 to 5 |
| `-2`, `-3`, `-4` | Window scale (default 3: 960x600) |
| `-fullscreen` | Borderless fullscreen |
| `-aspect` | Stretch to 4:3, the shape on 1993 monitors |
| `-nomouse` | Don't capture the mouse |
| `-novsync` | Don't wait for the display refresh. Can tear |
| `-pitchshift` | Give sound effects a random pitch each time they play, as the Linux source did |
| `-file x.wad` | Load extra WADs |
| `-nomonsters`, `-fast`, `-respawn` | Gameplay variations |

| Environment variable | Effect |
|---|---|
| `SDL_SOUNDFONTS` | A `.sf2` SoundFont; FluidSynth plays the music instead of the Windows synthesizer |
| `DOOMWADDIR` | Folder to look for the IWAD in |
| `DOOM_DUMP_FRAME=n` | Write frame n to `doomframe.ppm` |

## Troubleshooting
| Problem | Fix |
|---|---|
| "Failed to load SDL3 library" or a missing DLL | Run `./build-win-x64.sh` again to copy the DLLs |
| Error box "W_InitFiles: no files found" | No IWAD found. Check the file name and that it is in the folder you start `doom.exe` from |
| `command not found` for `gcc` or `make` | Use the MSYS2 **UCRT64** shell |
| Windows SmartScreen warning | The exe is unsigned. Choose "More info", then "Run anyway" |

## License
This project is released under the GNU General Public License, version 2. See `LICENSE.TXT`.
