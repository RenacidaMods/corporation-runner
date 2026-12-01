# Corporation Runner 0.1

Play **Corporation** (Core Design / Virgin Games, PC, 1991; sold as Cyber-Cop in North America) on a modern Windows PC: no DOSBox, modern controls and a sharp picture. Made by RenacidaMods.

**You need your own copy of the PC (DOS) version of the game.** Nothing from the game is included here, and the runner changes none of your game files.

## What it is

One Windows program that holds a small purpose-built 1991 PC (an 8086 processor, an EGA/VGA card, an AdLib sound card, a mouse and the DOS services the game uses) and runs your own CORP.EXE inside it. The game itself is untouched: everything below is done around it, in memory, while it runs.

## What you get

- **Modern controls.** W A S D to walk and sidestep, hold the right mouse button to turn, the mouse moves the pointer. The original controls were the game's weak point.
- **A sharp 3D view.** Walls, floors and objects are drawn again at your screen's resolution from the game's own drawing list, in square pixels.
- **Smooth movement.** The game thinks 18 times a second. The runner fills in the pictures between, at your monitor's refresh rate, and mouse turning follows the mouse with no delay.
- **The original AdLib sound effects**, and a cue when you are hurt (a sound and a red flash at the edge of the view). The original is silent when enemies hit you.
- **A big map on Tab**: the whole floor's walls with you on it. It shows only while your map computer is on your back and has power, exactly like the game's own small map.
- **A floors-visited list**: a text file the runner keeps as you play (which floors you have been on, where you have used a security terminal, what your clearance opens).
- **One correction to the 1991 game**: its security cameras could see through walls along one diagonal, from a wrong number in a table. It is put right in memory; `cameras=original` in the settings leaves it as it was.
- **Your saved game works both ways.** The runner uses the game's own save file (CORPRTNS.DAT), so a game saved in DOSBox loads here and the other way round.

## Install

1. Unzip everything into the folder that holds your CORP.EXE.
2. Run `corporation.exe`.

It starts full screen. Alt+Enter switches between full screen and a window.

Windows may show a "Windows protected your PC" notice the first time, because the program is not signed. Choose "More info", then "Run anyway".

If the runner can't find the game it says where it looked. You can also keep it in a folder of its own and write a line `game=C:\path\to\your\game` in `corporation.ini` beside it.

## Keys

| Key or button | What it does |
|---|---|
| W / S | Walk forward / back |
| A / D | Sidestep left / right |
| Hold right mouse button + move mouse | Turn |
| Mouse + left button | Move the pointer and click. In the 3D view the pointer is a crosshair: click to fire (or punch with no gun). On the icon bar: use that icon. |
| Right mouse button (tap) | Close a full-screen panel (keypad, lift, terminal, item close-up) |
| E | Use (the hand icon) |
| R | Look (the eye icon) |
| Q | Next item you carry |
| F | Jump, or stand up after crouching |
| C | Crouch |
| Hold T | Repair the item you are holding |
| G | Take out your ID smart card |
| P | Pause |
| Tab | Big map (needs the map computer on your back, with power) |
| F11 | Step through the three ways of moving: smooth with instant mouse turning, smooth, as the game |
| Alt+Enter | Full screen / window |
| Ctrl+F10 | Free the mouse from the window |

The game's original keys still work as well.

## Settings

Copy `corporation-settings-example.ini` to `corporation.ini` in the same folder and take the `;` off the lines you want. The same names work as command line options with `--` in front.

| Setting | What it does |
|---|---|
| `window` | Start in a window, not full screen |
| `game=FOLDER` | Where your copy of the game is |
| `mouse-speed=1.5` | Faster or slower mouse (1.0 is normal) |
| `volume=0.8` | Sound volume, 0 to 1 |
| `mute` | No sound |
| `hit-cue=off` | No cue when you are hurt (also `sound`, `flash`) |
| `view=original` | The game's own chunky picture, not the sharp view |
| `smooth=off` | The game's own 18 pictures a second (also `delayed`) |
| `controls=original` | The game's 1991 keys only |
| `cameras=original` | Leave the camera fault as it was in 1991 |
| `aspect=4:3` | Tall pixels, as on a 1991 monitor (turns the sharp view off) |
| `journal=FILE` | Where the floors-visited list is kept (`journal=off` for none) |

## What has and hasn't been tested

- Tested with one copy of the game: CORP.EXE of 178,256 bytes, MD5 `1329848639f2af9e7b67134352fe7cd7`. Every change the runner makes checks the game's code first, so a different version should fall back to the game's own picture or keys where it isn't recognised. That has not been tried.
- Tested on one PC: Windows 10, a 3840 x 2160 screen at 120 Hz. The game has been played through to its ending in the runner.
- The intro (INTRO.BAT, I.EXE) is not played. The runner starts the game itself.
- There is no music during play, as in the original PC game.
- Enemies and doors still move in the game's 18 steps a second while your own movement is smooth.
- With `view=original` the big map on Tab is not available.

## Finishing the game

The PC game seems never to have had a written walkthrough. `GUIDE.md` has what was worked out from the game's own code: which security clearance opens which floor, and how the game is won. It is all spoilers.

## Found a bug?

Please open an issue at https://github.com/RenacidaMods/corporation-runner/issues and say:

- what happened, and what you expected
- where in the game you were (which floor, what you were doing)
- your PC (Windows version, graphics card, screen resolution)
- a screenshot if you can

Attaching `corporation.log` (written beside the program every time it runs) helps a lot. Reports that it runs well are welcome too, especially with a different copy of the game.

## Building from source

Windows, Visual Studio 2022 (its own CMake), 32-bit.

1. Put a 32-bit SDL3 development copy in `vcpkg_installed/x86-windows` (`include`, `lib/SDL3.lib`, `bin/SDL3.dll`), for example from vcpkg's `sdl3:x86-windows`.
2. `bash tools/build.sh Release`

`corporation` is the program. `corprun` is a test driver with no window (timed keys in, pictures out).

`tools/corp_controls_patch.py` is a separate small tool: it makes a patched copy of your CORP.EXE with the same modern controls, for playing in DOSBox.

## Credits and licences

- Corporation is the work of Core Design, published by Virgin Games (1991). This project is not connected with them. You need your own copy.
- The runner: RenacidaMods, MIT licence (`LICENSE.txt`). That covers the runner's own source only: not the game, which is not part of this project, and not the two third-party parts below, which keep their own licences.
- The AdLib sound chip is ymfm by Aaron Giles (BSD 3-clause): `licences/ymfm-LICENSE.txt`.
- The window, input and sound output are SDL 3 (zlib licence): `licences/SDL3-LICENSE.txt`.
- `vcruntime140.dll` is Microsoft's Visual C++ runtime, included as Microsoft allows.
