# Rumo Micro · 57 games and ports for the Powkiddy Q20 Mini

[Home](README.md) · [Launcher controls](README.md#controls) · [ROM folders](README.md#where-to-put-roms)

Open **Games → Games & ports** to play the native games bundled with [Rumo Micro 1.0.0](https://github.com/PinkisBFG/Rumo-Micro/releases/tag/v1.0.0). No ROM collection is required. Pick a game with the D-pad and press **A** to launch it. Press **Y** before launching for a control hint. Each Freedoom campaign has its own entry and save folder.

## Action and adventure

| Game | What to expect |
| --- | --- |
| Anarch | Explore a pixelated first-person shooter. |
| Freedoom - Phase 1 | Fight through four episodes in the native Chocolate Doom engine. |
| Freedoom - Phase 2 | Play a second campaign with its own saves. |
| Hydra Castle Labyrinth | Find equipment and fight bosses as you explore a castle. |
| Liero | Dig tunnels and duel a computer-controlled worm. |
| Meritous | Charge PSI pulses and explore the Orcus Dome. |
| Super Methane Brothers | Trap monsters with a gas gun and throw them across the room. |
| SuperTux | Run and jump through a side-scrolling platform adventure. |

**Freedoom** uses the D-pad to move and turn, **A** to fire, **X** to interact, **L / R** to strafe and **START** for the menu.

## Arcade and flight

| Game | What to expect |
| --- | --- |
| Apricots | Fly a biplane and defend your airfield. |
| Falling Time | Slip through the platforms before the ceiling catches you. |
| H.E.R.O.E.S. | Cut off rival light cycles with your trail. |
| Hocoslamfy | Flap through narrow gaps in the bamboo. |
| Homing Fever | Evade guided missiles in a small plane. |
| OpenTyrian | Upgrade your ship in a vertical shoot ’em up. |
| Spout | Use a stream of particles to fly and carve a path. |
| Super Transball 2 | Control your thrust and retrieve a sphere. |

## Puzzles, strategy and board games

| Game | What to expect |
| --- | --- |
| ASCIIpOrtal | Link two portals to escape each room. |
| Biniax 2 | Match colors to keep a path open. |
| BlockOut II | Rotate falling pieces to complete layers in 3D. |
| Shifty Pills | Line up matching pills in groups of three. |
| Shisen-Seki | Connect matching tiles with a clear path. |
| Spartak Chess | Choose a difficulty and play against Stockfish. |
| Tile World | Work through the introductory tile puzzles. |
| VWordle | Guess the hidden word with the on-screen keyboard. |
| Wizznic! | Push matching blocks together to clear each level. |
| Worship Vector | Place defenses to stop incoming waves. |
| Yatka | Stack falling blocks and clear rows. |

## Simon Tatham’s Portable Puzzle Collection

These 30 puzzles run natively on the handheld. For a first game, try **Bridges**. Move to an island and hold **L** while pressing a direction to draw a bridge. For something quicker, open **Fifteen** and slide the tiles into numerical order.

| Group | Games |
| --- | --- |
| Paths and connections | Bridges, Net, Netslide, Pearl, Signpost, Slant, Tracks, Untangle |
| Hidden information | Black Box, Guess, Mines |
| Grids and deduction | Dominosa, Light Up, Magnets, Mosaic, Palisade, Pattern, Range, Rectangles, Singles, Tents, Unruly |
| Movement and color | Cube, Fifteen, Flip, Flood, Pegs, Same Game, Sixteen, Twiddle |

| Button | During a puzzle |
| --- | --- |
| D-pad | Move the cursor or a piece |
| A / B | Primary and secondary actions |
| X / Y | Undo and redo |
| L or R + direction | Alternate moves in puzzles that use them |
| START | Show the rules and pause menu. Press A to resume, X to restart or START for a new puzzle. |
| SELECT | Save the current puzzle and return to the launcher |

Each puzzle keeps a separate `session.sav` under `RumoMicro/ports/puzzle-<id>/` on MAIN. Back up these files before rewriting a card.

## Installing a native game

Use a compatible Linux ARMv5 soft-float executable with its assets. Create `RumoMicro/ports/my-game/` on MAIN, put the executable in that folder, give it execute permission and save the following as `game.ini` alongside it.

```ini
format=1
title=My Game
executable=game
workdir=.
description=A short description of the game.
controls=D-pad to move, A to jump
```

Use paths relative to the game directory. The launcher starts the executable directly. It does not interpret shell commands in `game.ini`. An optional `icon.png` should be 32 × 32 pixels, with a maximum of 64 × 64 pixels and 64 KiB. Choose **Settings → Rescan games** to refresh the library. The launcher supports up to 64 native entries including the bundled games.
