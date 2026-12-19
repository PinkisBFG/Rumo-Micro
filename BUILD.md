# Building Rumo Micro 1.0.0 for the Powkiddy Q20 Mini

[Home](README.md) · [Games & ports](GAMES.md) · [Source archive with pinned dependencies](https://github.com/PinkisBFG/Rumo-Micro/releases/download/v1.0.0/Rumo-Micro-Q20-1.0.0-source.zip)

## What the sources cover

The repository contains the launcher and session manager, battery and input handling, a native front end for Simon Tatham’s puzzles, and the image packaging and verification tools. The release archive `Rumo-Micro-Q20-1.0.0-source.zip` also supplies the pinned puzzle source archive, its license and `stb_image.h` under `work/`.

The target is the Powkiddy Q20 Mini, using an ARM926EJ-S CPU and the ARMv5 soft-float ABI. The image uses board support from [MiyooCFW 2.0.0 beta2](https://github.com/TriForceX/MiyooCFW/tree/67298a0d2d6960aee62bfe66d753f9aff36bda3d), Linux 5.15.141 and Buildroot 2022.02.9 with uClibc. Zig links the Rumo binaries statically with musl. The QEMU build environment runs separately on the PC.

## Compile the launcher and puzzles

On Windows x64, install Python 3.12 and Zig 0.13.0. Extract the source archive, open PowerShell in the folder containing `build.py` and run the following commands.

```powershell
python -m pip install Pillow dissect.btrfs==1.10
python build.py work
```

The ARM binaries are `work/overlay/rumo-micro` and `work/overlay/engines/rumo-puzzles`. The script also compiles Linux x86-64 and ARM test programs. The launcher version comes from `RM_VERSION` in `micro.h`.

When working from a Git checkout, the build script checks dependency hashes before compilation. If the upstream puzzle download has changed, use the `work/` folder in the release source archive. It contains revision `puzzles-20261129.8291b01`.

## Package the SD image

Packaging requires a separate, verified development base. The base supplies the bootloader, kernel, root filesystem, artwork, emulators and other games. It is not necessary to compile the launcher or to install the ready-to-write release image.

| Input | Value |
| --- | --- |
| Local build input | `work/Rumo-Micro-Q20-0.2.15-battery-fix.img` |
| Required SHA-256 | `e5598b7acb788da4cdd8a480571e16eb583cf8c01f9740d05d85155c72665b96` |

The development base is separate from the release downloads. Use an ordinary image file in the work directory. Never supply a physical drive. Install 7-Zip, place the verified base in `work/` and run the following commands once compilation finishes.

```powershell
python prepare_tools.py work --seven "C:\Program Files\7-Zip\7z.exe"
python package.py work outputs
```

The tool downloads are pinned in `image-tools.lock.json`. Packaging uses a copy of the input image. The BOOT text label and Linux release identifiers identify the build. The launcher, games and guides live on MAIN. The packager checks the boot region against the base, validates both Btrfs filesystems and compares the embedded files with the build outputs.

## Verification

- The Linux test environment exercises the launcher on x86-64 and under ARM926 user-mode emulation. The tests compare icon rows across the four themes and check the simulated power supply, input and pause behavior.
- The library check expects 57 entries. Each of the 30 puzzles generates and draws a board, processes simulated input, saves a session and reloads it.
- The archive check verifies ZIP integrity and the SHA-256 of the extracted image. Logs are written to `work/image-tools/`. The startup report is `work/startup-verification.json`.

These tests do not model the complete Q20 board. Physical checks still include first boot and card expansion, keypad response, display and sound, real charging behavior, in-game performance and safe shutdown.

## Source and license records

The MIT [license](LICENSE) covers the original Rumo work. On MAIN, `RumoMicro/licenses/base-source-map.json` lists upstream revisions and `RumoMicro/licenses/base-NOTICES.txt` describes the board changes. See `RumoMicro/content-provenance.json` for game and emulator sources. Third-party components retain their own licenses.
