# POSTAL-PS3

A native homebrew port of [POSTAL](https://github.com/RWS-Studios/POSTAL-SourceCode)
(Running With Scissors, 1997) for the PS3, with its add-ons Special
Delivery and Super Postal.

## Lineage

In 2016 Running With Scissors released the source code of POSTAL, in the
updated form of its Steam release (with the 2015 update's twin-stick
controls). This project is built on that source code and
adds a native PS3 platform layer underneath it (video on the RSX, audio,
input, system integration), with no SDL. In short:

```
POSTAL (Running With Scissors, 1997) -> POSTAL-SourceCode (2016) -> POSTAL-PS3 (this project)
```

RWS's original README is kept as [`README-RWS.md`](README-RWS.md).

## Tested games

The free Steam release of **POSTAL** (POSTAL Classic and Uncut), with
**Special Delivery** and **Super Postal**, has been tested on real hardware
from the first level to the ending, every campaign and the Gauntlet
levels.

Other releases of the data should work the same way, but haven't been
tested.

## Features

- **Video**: 1280x720 output at a stable 60 fps. The game runs at 640x480
  (the original), 854x480 or 1280x720, scaled by the RSX to 720p; at
  1280x720 the menus and the HUD are scaled up with it.
- **GPU renderer**: the scene (backgrounds, sprites, alpha effects) and
  the 3D characters are drawn by the RSX, the 8-bit palette included. The
  game's logic stays on the PPU. The original **software renderer** can
  still be chosen in the menus; with it the 3D characters and the fire are
  drawn on the SPUs and the 2D on both hardware threads of the PPU.
- **Display options** (Options -> Display): gamma, saturation, color,
  **screen size** (80-100 %, for TVs that cut the picture's edges),
  aspect ratio (original or stretched), **filter** (smooth or sharp),
  resolution, **FPS** (60, or 30 like in the '90s), FPS counter and
  renderer (GPU or software).
- **Input**: DualShock 3 with POSTAL's twin-stick controls (left stick
  moves, right stick aims, in 360 degrees or 8 directions), every button
  rebindable from the in-game menus. L1 / R1 go through the weapons in the
  order of the toolbar, with half the original's wait between changes.
- **Player 1 always has control**: a pad that powers off and comes back
  takes over the game again.
- **Settings that survive updates**: the package brings the PS3's default
  settings (`POSTAL.DEF`) and the game makes your `POSTAL.INI` from them
  the first time; installing a newer package doesn't touch it.
- Clean exit to the XMB from the game's Quit option or the PS button.

## Requirements

- A PS3 capable of running homebrew (HEN or CFW).
- Your own legally-owned copy of POSTAL. **No game data is included in
  this repository or in any release build** -- see
  [Installation](#installation).
- To build from source: the [ps3dev / PSL1GHT](https://github.com/ps3dev)
  toolchain (`ppu-gcc`, `spu-gcc`, PSL1GHT SDK, `make_self_npdrm`,
  `pkg.py`).

## Installation

Install `postal-ps3-1.0.pkg` from the XMB (shows up as "POSTAL"). This
creates `/dev_hdd0/game/POSTALPS3/USRDIR/` with empty `res/` and `title/`
folders. By FTP, copy the two folders of the same name from your PC
installation of POSTAL into them:

```
POSTALPS3/USRDIR/res/game/game.sak       <- required
POSTALPS3/USRDIR/res/shell/shell.sak     <- required
POSTALPS3/USRDIR/res/...                 <- the rest of res/, as it is
POSTALPS3/USRDIR/title/...               <- the title screens
```

Copy only `res` and `title`: **not** the PC version's `POSTAL.INI` (it has
Windows settings). To go back to the PS3's defaults, delete
`USRDIR/POSTAL.INI`.

## Building from source

1. Install the [ps3dev toolchain](https://github.com/ps3dev/ps3toolchain)
   (third-party, not part of this project -- these are its own official
   instructions):

   ```bash
   git clone https://github.com/ps3dev/ps3toolchain.git
   cd ps3toolchain
   export PS3DEV=/usr/local/ps3dev
   export PSL1GHT=$PS3DEV
   export PATH="$PATH:$PS3DEV/bin:$PS3DEV/ppu/bin:$PS3DEV/spu/bin"
   ./toolchain.sh
   ```

2. Clone this repository and build:

   ```bash
   git clone https://github.com/stingziz0u/POSTAL-PS3.git
   cd POSTAL-PS3
   make -C ps3 -j$(nproc)               # -> ps3/postal-ps3-1.0.pkg
   make -C ps3 PS3_TEST=1 -j$(nproc)    # -> ps3/postal-ps3-test-1.0.pkg
   ```

The **test build** (`PS3_TEST=1`) is for running through the whole game:
the Dude takes no damage, has every weapon with infinite ammo, his weapons
kill with one shot and L3 skips to the next level. It installs over the
normal package (same APPID) without touching the data or the settings.

`src/` holds the game's source code as RWS released it (the game, RSPiX
and WishPiX), with the PS3 layer added inside; `ps3/` holds the build and
the package. Everything specific to this port:

- **`ps3/Makefile`** -- builds the game, the PS3 layer and the SPU program,
  and packages them.
- **`src/RSPiX/Src/BLUE/ps3/`** -- the PS3 layer: `Bdisp.cpp` (video modes),
  `ps3_gpu.c` (the RSX), `Bsound.cpp` (the audio port), `Bjoy.cpp` and
  `ps3_pad.c` (the DualShock 3), `Bmain.cpp` (start, the XMB, files),
  `ps3_spu3d.c` (the SPUs), `ps3_band.c` (the PPU's second thread), the
  log.
- **`src/ps3gpuscene.cpp`** -- the scene and the 3D characters on the RSX (the
  GPU renderer).
- **`ps3/spu/`** -- the SPU program (the software renderer's 3D and fire).
- **`ps3/shaders/`** -- the RSX's shaders. Their binaries are already in
  the tree (`ps3_gpu_shaders.h`): `build_shaders.sh` regenerates them and
  is not part of the normal build.
- **`ps3/pkgfiles/`** -- what the package brings (`POSTAL.DEF`, the empty
  folders), and **`ps3/ICON0.PNG`**, the XMB icon.

### Logs

The release build writes nothing to the HDD but your settings and saves.
For troubleshooting, put a file named `logs.txt` (any content, even empty)
in `USRDIR`: the next start writes `postal_log.txt` next to it, with fps
and per-stage timing figures. Delete `logs.txt` to turn it off again. In
the test build, `logs.txt` also enables `autonext.txt` (in `USRDIR`, with
a number of seconds inside, 60 if empty): every level ends by itself after
that much play time.

## Controls

| Action | Button |
|---|---|
| Move | Left stick, D-pad |
| Aim | Right stick |
| Fire | R2 |
| Duck | L2 |
| Prev / Next weapon | L1 / R1 |
| Holster | Triangle |
| Rejuvenate | Cross |
| Execute | Square |
| End the level (once its goal is met) | Circle |
| Walk (hold) | L3 |
| X-Ray All | R3 |
| Suicide | Select |
| Menu / pause | Start |

Running is the default, as in the 2015 update (the PC's Shift walks), and
the left stick sets the speed. Everything except Start is rebindable from
Options -> Controls -> Buttons; Options -> Controls -> Aiming picks 360
degrees or 8 directions. The weapon keys of the PC (MachineGun, Shotgun...)
are in the list too, unbound.

## Known limitations

- No multiplayer and no level editor (both are left out of the build).
- DualShock 3 only: no USB keyboard or mouse.

## Credits

- [Running With Scissors](https://runningwithscissors.com/), for POSTAL
  and for releasing its source code.
- The [ps3dev](https://github.com/ps3dev) and PSL1GHT developers, for the
  toolchain and SDK this port is built with.

## License

GPLv2, as RWS released the source code (see [`LICENSE`](LICENSE)).

POSTAL's data is © Running With Scissors. No game data files are included
in this repository. You need your own legally-owned copy of the game.

## AI disclosure

This project's code was written collaboratively with Claude (Anthropic),
working through this port with me in real time over many sessions.
Every bit of testing and debugging were made by me on real hardware.
