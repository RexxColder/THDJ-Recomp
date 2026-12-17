# Windows build (THDJ / ps2-native-recomp)

THDJ runs with the Windows support of `ps2-native-recomp`: llvm-mingw (Clang), SDL2 and wgpu-native
(WebGPU on Direct3D 12 or Vulkan). The runtime has no GTK4, ALSA, PipeWire, evdev or X11 dependency;
those are Linux-only pieces of the old GTK4 launcher, not of `ps2run`. Paths and environment values are
UTF-8 inside the runner (`runtime/include/ps2/os.hpp`), and the file/directory helpers already use the
wide Windows APIs.

## Toolchain

Windows builds use **Clang** (`llvm-mingw`, UCRT, x86_64). MSVC / Visual Studio is not a supported
compiler for this tree: the vector units use Clang's `__attribute__((vector_size))` and builtins such as
`__builtin_elementwise_min` and `__builtin_reduce_or` (`runtime/include/ps2/vu_ops.hpp`), and
`CMakeLists.txt` stops with a clear error when the compiler is not Clang. This is different from
BT3-Recomp, whose runtime builds with MSVC/clang-cl; llvm-mingw is the Windows toolchain here.

Pinned versions used by the repository scripts:

| Component | Version | Fetched by |
|---|---|---|
| llvm-mingw (UCRT) | 20260908 | `scripts/portable.ps1`, `scripts/fetch_win_cross.sh`, `scripts/bootstrap.ps1` |
| SDL2 (mingw x86_64) | 2.32.10 | `scripts/fetch_sdl2.sh` |
| wgpu-native (windows-x86_64-gnu) | v29.0.1.1 | `scripts/fetch_wgpu.sh` (Windows), `scripts/fetch_win_cross.sh` |
| DXC `dxcompiler.dll`/`dxil.dll` (optional, for Direct3D 12) | v1.9.2609 | `scripts/fetch_dxc.sh` |
| FreeType (optional, smooth front-end text) | any MinGW/static build | not bundled |

## Build on Windows (Git Bash / MSYS2)

With llvm-mingw, CMake, Ninja, Python and Git on `PATH` (for example `scripts/bootstrap.ps1` or the
portable tools that `Start.cmd` downloads):

```sh
bash scripts/setup.sh --native-only

cmake -S . -B build/native-thdj -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_CXX_FLAGS="-mavx2 -ffp-contract=off" \
  -DPS2_GENERATED="$PWD/generated/thdj"
ninja -C build/native-thdj ps2run
```

`scripts/setup.sh` fetches `third_party/wgpu-native` (Windows release) and `third_party/sdl2` (SDL2
mingw development package), and `scripts/fetch_dxc.sh` if it is absent. `-mavx2` is optional: keep it
only when the target PC has AVX2 (otherwise drop it; `-ffp-contract=off` must stay). The generated game
sources (`generated/thdj`) are game-derived and are not part of the public repo; keep them on your own
machine.

Optional switches:

- **IOP AOT (all 11 THDJ modules, on by default when built):** add
  `-DPS2_IOP_AOT_IRX="$PWD/iop_irx"` (with the disc's `*.IRX` files in `iop_irx/`; the default
  `PS2_IOP_AOT_MODULES` has the 11 THDJ modules and their bases). On a native Windows build
  `ioprecomp.exe` runs at build time. Without this option no module is translated and the runner
  stays 100 % IOP-interpreted; when translations are built `PS2_IOP_AOT=0`/`off`/`none` goes back
  to the interpreter.
- **FreeType:** found automatically when CMake sees a FreeType built for the target. Without it the
  front-end (`--frontend`) uses its built-in pixel font (and still draws the logo); no DLL is needed.
  Do not link a Linux `libfreetype.so` into a Windows build: if cross-compiling from Linux, pass
  `-DPS2_FREETYPE=OFF` unless you have a Windows/MinGW FreeType in `CMAKE_PREFIX_PATH`.
- **Single-file link (`PS2_WIN_STATIC=ON`):** links SDL2 and the C++ runtime statically (`scripts/pack_runner.sh`).

The build copies `SDL2.dll` (unless static), the optional DXC DLLs if present, and the front-end assets
(`assets/frontend-logo.png`, `assets/frontend-ui.ttf`, `assets/frontend-ui-regular.ttf`,
`assets/frontend-ui-LICENSE.txt`) next to `ps2run.exe`. `frontend-logo.png` is ignored by the generic
`*.png` rule in `.gitignore`; add it with `git add -f` when keeping the front-end assets in a repo.
Without the assets the front-end still works (gradient background, pixel font, or `%WINDIR%\Fonts`
when FreeType is enabled).

## Cross-compile from Linux (llvm-mingw + Wine bench)

The repository ships pinned download scripts and a Wine bench (`scripts/wine-bench.sh`):

```sh
sh scripts/fetch_win_cross.sh   # third_party/llvm-mingw, third_party/sdl2, third_party/wgpu-native-win

cmake -S . -B build/win-thdj -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/mingw-cross.cmake" \
  -DPS2_MINGW_ROOT="$PWD/third_party/llvm-mingw" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS="-mavx2 -ffp-contract=off" \
  -DPS2_GENERATED="$PWD/generated/thdj" \
  -DPS2_WGPU_DIR="$PWD/third_party/wgpu-native-win" \
  -DCMAKE_PREFIX_PATH="$PWD/third_party/sdl2" \
  -DPS2_FREETYPE=OFF
ninja -C build/win-thdj ps2run
```

`-DPS2_FREETYPE=OFF` avoids picking up the host's Linux FreeType: `cmake/mingw-cross.cmake` searches
libraries and headers with `BOTH` root modes. The cross build also leaves `PS2_IOP_AOT_IRX` empty by
default, because `CMakeLists.txt` would try to run the freshly built Windows `ioprecomp.exe` as a
build-time host tool; enable IOP AOT in a native Windows build (or pre-generate `iop_aot/` with a host
`ioprecomp`). Run the result with Wine:

```sh
env WINEPREFIX="$HOME/.cache/ps2-wine-bench" SDL_AUDIODRIVER=dummy \
  wine build/win-thdj/ps2run.exe <elf> --disc <image.iso> --frames 30
```

The normal `scripts/wine-bench.sh` flow assumes `games/<name>/` and `generated/<name>` from
`scripts/port.sh`; for THDJ pass the same flags manually or reuse its Wine prefix/DXC setup.

## Running a portable THDJ folder

The runner's own front-end (`--frontend`, SDL2, same window and process as the game) is portable and
reads the same `settings.json` as the Linux launcher. A Windows folder can be laid out as:

```
THDJ-Windows/
  ps2run.exe
  SDL2.dll                      (not needed with PS2_WIN_STATIC=ON)
  dxcompiler.dll, dxil.dll      (optional, Direct3D 12 shader compiler)
  assets/                       frontend-logo.png, frontend-ui*.ttf, frontend-ui-LICENSE.txt
  settings.json                 relative paths; runtime_dir defaults to its own folder
  data/SLUS_214.56              boot ELF from your own disc
  data/disc.iso                 your own disc image (or an extracted disc folder with disc_manifest.tsv)
  game/                         entries.txt, keys.ini, vu0/, vu1/, logs/
  savedata/thdj.ps2             memory card (starts empty if missing)
```

`settings.json` uses the fields `elf`, `disc`, `game_dir`, `memcard`, `load_state`, `window`,
`fullscreen`, `widescreen`, `env`, `env_extra`; relative paths resolve against
`runtime_dir` (the file's folder when `runtime_dir` is omitted). There are no profiles: one run, with
everything recompiled always on (the old `profiles` / `profile` keys are ignored):

```json
{
  "elf": "data/SLUS_214.56",
  "disc": "data/disc.iso",
  "game_dir": "game",
  "memcard": "savedata/thdj.ps2",
  "window": true,
  "fullscreen": false,
  "widescreen": false,
  "env": {
    "PS2_PRESENT_MODE": "mailbox",
    "PS2_FRAME_LATENCY": "1",
    "PS2_PRESENT_SKIP": "0",
    "PS2_GPU_HW": "1",
    "PS2_NO_F1": "1",
    "PS2_SDL_RENDERER": "1"
  }
}
```

Double-click `ps2run.exe` (no arguments) or run `ps2run.exe --frontend --settings settings.json`: the
same front-end opens. When the settings name no disc or the boot ELF / disc is missing, the front-end
opens on its **install screen** (pick the ISO with the built-in browser) and runs `first_run.py --iso
<image> --root <folder>` next to the exe, which verifies the image and extracts it to
`data/disc/disc_manifest.tsv` (read directly, no ISO). That installer needs **Python 3** (Linux deploy
layout); a `ps2run.exe` folder without Python must provide `data/` by hand and point `elf` / `disc` at
it. The GTK4 launcher (`launcher/launcher.py`, `.desktop`, `install game.sh`) is Linux-only; the
upstream PowerShell app (`Start.cmd`, `app/`) is a separate generic ps2-native-recomp launcher, not a
THDJ launcher. See [`frontend-installer.md`](frontend-installer.md).

## Verification status

- Linux native build and headless smoke/replay are verified by the THDJ test flow.
- The Windows cross-compile was verified with llvm-mingw 20260908, SDL2 2.32.10 and wgpu-native
  v29.0.1.1 (`PS2_FREETYPE=OFF`): `ps2run.exe` runs under Wine on Linux (headless software GS with
  Vulkan for the blit path) with the same frame hash and 900-frame smoke numbers as the Linux build,
  and `--frontend` starts and exits under Wine + Xvfb. The double-click entry and the ISO installer
  screen were verified on Linux/Xvfb only (the installer is Python + `tools/ps2_disc_toolkit`; not
  verified on Windows). A real Windows desktop, native D3D12/Vulkan
  present, SDL window/audio/pad, DXC, IOP AOT and the FreeType-smooth front-end still need testing
  on Windows hardware.
