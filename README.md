# RequiemResolution

Stops *Requiem: Avenging Angel* (1999) from changing the Windows resolution. The game runs in a
borderless window covering the primary monitor, so there is no flicker between movies, menus and
the 3D world.

## Install

Copy `d3d9.dll` and `RequiemResolution.ini` to the game folder (where `3DFX.exe` and `D3D.exe` are).
No game file is replaced, and it works together with RequiemPad's `dinput.dll`.

To uninstall, delete the two files (and `RequiemResolution.log`).

## Picture quality

- **3D world, `3DFX.exe` (recommended):** drawn by nGlide at the resolution chosen in
  `nglide_config.exe`. Use your monitor's resolution.
- **3D world, `D3D.exe`:** drawn at the resolution chosen in the game's Display options.
- **Movies and menus:** always 640x480 images, enlarged to the screen.
- **Proportions:** `KeepAspect=1` in the INI shows movies and menus in 4:3 with black bars. For the
  3D world of `3DFX.exe`, use "Aspect ratio" in `nglide_config.exe`.

## How it works

The DirectDraw (`ddraw.dll`) and Glide (`glide2x.dll`) wrappers shipped by GOG both draw through
Direct3D 9. This `d3d9.dll` is loaded in place of the Windows one, forwards everything to it, and
creates full screen devices as windowed ones. It also converts cursor positions, because the menus
expect them in 640x480.

Only tested with the GOG version, with nGlide on its DirectX backend.

## Build

MSYS2 (same packages as RequiemPad):

    pacman -S --needed mingw-w64-i686-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja
    ./build-msys2.sh

The output goes to `dist/`. `build-msys2/host.exe` is a test program that opens full screen devices
and checks that the display mode does not change.

## Troubleshooting

Check `RequiemResolution.log`, created next to the DLL. If it does not appear, the game did not load
the DLL or the folder is not writable. `Borderless=0` in the INI turns the DLL off.

## License

[MIT](LICENSE), copyright (c) 2026 M3t4l. MinGW builds include the MinGW-w64 runtime; `build-msys2.sh` copies its notices to `dist/`.

This is an unofficial fan project, not affiliated with the developers or publishers of the game. No game files are included.
