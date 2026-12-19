# Rumo Micro · Custom firmware for the Powkiddy Q20 Mini

**Rumo Micro** is a lightweight Linux custom firmware (CFW) for the **Powkiddy Q20 Mini**. Built on MiyooCFW, it boots straight into a button-driven launcher designed for the handheld’s 320 × 240 screen and 32 MB of RAM.

[**Download the 1.0.0 microSD image**](https://github.com/PinkisBFG/Rumo-Micro/releases/download/v1.0.0/Rumo-Micro-Q20-1.0.0.img.zip) · [SHA-256 checksums](https://github.com/PinkisBFG/Rumo-Micro/releases/download/v1.0.0/Rumo-Micro-Q20-1.0.0-SHA256SUMS.txt) · [Release notes](https://github.com/PinkisBFG/Rumo-Micro/releases/tag/v1.0.0)

- **Play straight away.** The [57 native games and ports](GAMES.md) include SuperTux, OpenTyrian, both Freedoom campaigns and 30 puzzles from Simon Tatham’s collection.
- **Bring your own ROMs.** Play Game Boy, Game Boy Color, GBA, NES, SNES, Master System, Game Gear and Mega Drive / Genesis games. See the [ROM folders and emulators](#where-to-put-roms).
- **Make it yours.** Choose from four themes, set a wallpaper for each and switch between English and Russian. Favorites, Recent and per-folder list views keep long game libraries manageable.

[Installation](#installation) · [Themes](#four-ways-to-browse) · [Controls](#controls) · [Power and battery](#power-and-battery) · [FAQ](#powkiddy-q20-mini-faq) · [Build guide](BUILD.md)

## Four ways to browse

| Luma · Dark settings | Chicago · Games & ports |
| :---: | :---: |
| ![Luma settings with a dark background and turquoise focus ring](luma.png) | ![Chicago library with six games in a classic desktop window](chicago.png) |
| **Nitro · Puzzle selection** | **Aero · Console folders** |
| ![Nitro’s two-column game picker on a striped background](nitro.png) | ![Aero with six example console folders and a blue glass background](aero.png) |

*Launcher previews at native resolution. Aero shows a sample library. The image ships with empty ROM folders.*

Each theme has its own icons, sounds and startup and shutdown screens. Luma and Nitro also have dark variants. To use your own wallpaper, copy a PNG, JPEG or BMP to `RumoMicro/wallpapers/` on the MAIN partition and open **Settings → Wallpaper**. Each theme remembers its own choice. Use 320 × 240 for a pixel-perfect fit. The limit is 640 × 480 and 2 MiB per file.

## Installation

> [!WARNING]
> This image targets the **Powkiddy Q20 Mini**. Writing it erases the entire selected card. Back up your games, saves and settings first. Other models and board revisions have not been verified.

1. Download [`Rumo-Micro-Q20-1.0.0.img.zip`](https://github.com/PinkisBFG/Rumo-Micro/releases/download/v1.0.0/Rumo-Micro-Q20-1.0.0.img.zip) and its [checksum file](https://github.com/PinkisBFG/Rumo-Micro/releases/download/v1.0.0/Rumo-Micro-Q20-1.0.0-SHA256SUMS.txt). The source archives are for developers.
2. Extract the ZIP. Check the SHA-256 of the `.img` against the matching line in the checksum file. On Windows, run `Get-FileHash .\Rumo-Micro-Q20-1.0.0.img -Algorithm SHA256` in PowerShell.
3. Use a disk image writer to write the extracted `.img` to your microSD card. Check the destination by size and drive name before starting.
4. Eject the card, insert it into the powered-off handheld and switch it on. The first boot expands **MAIN** to use the available space. Allow any automatic restart to finish.
5. For a first game, choose **Games → Games & ports**. Try **Bridges**, **OpenTyrian** or either **Freedoom** campaign. Press **Y** on a title for its controls.

### Where to put ROMs

On the card, open **MAIN → roms**. On the running system this folder is `/mnt/roms`. Use Linux with Btrfs support, or USB file transfer if your board exposes it. Windows may show only BOOT. **Decline any prompt to format the other partitions.**

| System | Folder | File types | Emulator |
| --- | --- | --- | --- |
| Game Boy | `GB` | `.gb` | Gambatte-DMS |
| Game Boy Color | `GBC` | `.gbc` | Gambatte-DMS |
| Nintendo Entertainment System | `NES` | `.nes` | RetroArch · QuickNES |
| Master System | `SMS` | `.sms` | PicoDrive |
| Game Gear | `GG` | `.gg` | PicoDrive |
| Mega Drive / Genesis | `MD` | `.md`, `.gen` | PicoDrive |
| Game Boy Advance | `GBA` | `.gba` | gpSP |
| Super Nintendo | `SNES` | `.sfc`, `.smc` | DrPocketSNES |

Run **Settings → Rescan games** after copying files. Use uncompressed ROMs for the best compatibility. No commercial ROMs or proprietary console BIOS files are bundled. gpSP uses an open BIOS replacement. QuickNES supports NES cartridges. Famicom Disk System images are excluded. Demanding GBA and SNES games may run below full speed.

## Controls

| In the launcher | Action |
| --- | --- |
| D-pad · A · B | Move, open or go back |
| L / R | Switch between Games, Favorites, Recent and Settings |
| X / Y | Toggle a favorite or show the selected game’s information |
| SELECT | Switch between tiles and a list inside a folder, Favorites or Recent |
| START | Open Settings |
| HOME or B at the top of Games | Open the power menu |

List view wraps long titles. Use up and down for individual games and left and right for pages. The launcher remembers the view for each folder. Games can use different controls. See the [complete game library](GAMES.md) for examples and puzzle shortcuts.

## Power and battery

- **Pause** by holding the left function button for about 0.2 seconds. Release it, then press it again, **A** or **START** to resume. The game pauses and the backlight turns off. The system still draws power.
- **Idle dimming** starts after 30 seconds in the launcher. Press a button to restore brightness.
- **Battery level** uses a fresh voltage reading at startup and smooths changes during play. A tilde (`~`) marks an estimate. A lightning bolt means the driver reports charging, a plug means external power or an active USB connection, and an up arrow means voltage is rising. A wall charger may provide power without a visible indicator.
- **Shutdown** through **HOME → Power off**. Confirm and wait for Linux to finish, then move the physical switch to **OFF** to disconnect power.

## Powkiddy Q20 Mini FAQ

### Can I install Rumo Micro on a Powkiddy V90 or Q90?

Version 1.0.0 is configured for the **Q20 Mini**. The V90, Q90 and other handhelds have no verified Rumo Micro image. Use a build intended for your exact model.

### Why does Windows only show BOOT?

The small BOOT partition holds startup files. Games and saves live on MAIN, which uses Btrfs. Open MAIN on Linux or use USB file transfer if your device supports it. Leave both partitions intact.

### Why are there no console folders on first boot?

Only systems with recognized games appear in the library. Copy a supported file to its [ROM folder](#where-to-put-roms) and choose **Settings → Rescan games**. The built-in games are under **Games → Games & ports**.

### Do I need a Game Boy Advance BIOS?

No separate BIOS file is required. The gpSP emulator uses an open BIOS replacement. Compatibility varies by game.

## System and credits

Rumo Micro uses the Q20 Mini board support from [MiyooCFW 2.0.0 beta2](https://github.com/TriForceX/MiyooCFW/tree/67298a0d2d6960aee62bfe66d753f9aff36bda3d), with Buildroot 2022.02.9, uClibc and Linux 5.15.141. Rumo provides the launcher, game session management, theme integration and first-boot storage setup.

[Simon Tatham’s Portable Puzzle Collection](https://www.chiark.greenend.org.uk/~sgtatham/puzzles/) powers 30 native puzzles. Both [Freedoom](https://freedoom.github.io/) campaigns run through Chocolate Doom. The original Rumo code and artwork use the [MIT license](LICENSE). Games, emulators, fonts and system software retain their own licenses. See `RumoMicro/licenses/` and `RumoMicro/content-provenance.json` on MAIN for credits, source references and checksums.

The [build guide](BUILD.md) covers the source package, automated checks and hardware testing limits. If you [report an issue](https://github.com/PinkisBFG/Rumo-Micro/issues), include your board revision if known, the game or theme and the steps that reproduce it.
