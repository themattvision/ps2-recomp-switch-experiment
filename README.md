# PS2 static recompilation on Nintendo Switch, a failed experiment

I tried to turn a PlayStation 2 game into a native program for the original Nintendo Switch. It boots, it plays, it saves, and it runs at about 3% of the speed it needs. I stopped here on 29 December 2026.

This repository is the code and the numbers, in case they save somebody else the same days of work.

**No game files are included.** No disc image, no executable, no translated game code, no textures, no text. You would need your own disc of The Sims Bustin' Out, European edition (SLES-52047). I don't provide it and I won't help you find it. This is a fan experiment with no connection to Electronic Arts, Maxis, Sony or Nintendo.

## Why I thought it could work

I had already used the same base to get this game running as a native iPhone app with touch controls. That port draws with Metal and lives in a separate project. A Switch has an ARM processor, a touch screen and real buttons, so I expected it to be a smaller step. It wasn't.

## What it is

The base is [ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp) by exoteric33, built on [ps2-web-recomp](https://github.com/snuri00/ps2-web-recomp) by Samir Nuri. It translates the PS2 main processor code to C++ and emulates the rest of the console. It targets Windows and Linux. I started from commit `be84718` (13 December 2026) and the upstream history is preserved here. The original README is in [docs/README-ps2-native-recomp.md](docs/README-ps2-native-recomp.md).

On top of that I added a Switch host (libnx for input, audio and files, deko3d for the GPU), controller and touch input, ARM NEON paths for the PS2 vector unit and the software rasterizer, and several attempts at moving the drawing to the Switch GPU.

Most of the code was written with AI coding agents that I directed, and tested on a real Switch OLED. Comments, messages and commit notes are mostly in Italian.

## What works

- The whole game program compiles for AArch64 and starts from the HOME menu
- Intro, title, Create a Sim, saving, closing, loading the save again, and the first playable location
- Buttons remapped by context, so the right button always confirms and the bottom one always cancels, with matching on-screen icons
- Every fast path is compared with the reference path, by comparing video memory or registers, and switches itself off if it finds a difference

Not tested on the console are a full playthrough, long sessions, docked mode and sound quality.

## The numbers

The European game needs 50 fields per second. All values are medians measured on a Switch OLED.

| Scene | Fields per second | Share of full speed |
|---|---|---|
| Name entry screen, first measured version | 2.78 | 5.6% |
| Name entry screen, after all the work | 5.08 | 10.2% |
| Create a Sim, body editor | 5.38 | 10.8% |
| First playable location, camera still | 1.38 | 2.8% |
| First playable location, camera rotating | 1.06 | 2.1% |

Later builds with more GPU work were slightly slower than 5.08 on the name entry screen (4.72 to 4.99).

### Where the time goes

First playable location, three instrumented samples of a single field that draws. A 25 fps picture allows 40 ms in total.

| Part | Time |
|---|---|
| Software rasterizer on the CPU | 1,096 to 1,135 ms |
| Everything else | 234 to 262 ms |
| of which PS2 vector unit programs (VU1) | 104 to 111 ms |

This table is why I stopped. If the GPU did all the drawing for free, the rest would still take about six times the whole budget.

### The same console running an emulator

I ran the same disc on the same Switch with [ARMSX2-nx](https://github.com/NaGaa95/ARMSX2-nx) 1.0.4, native resolution, stock clocks, no frame generation.

| Scene | Emulator |
|---|---|
| Name entry screen | 25 fps, full speed |
| Body editor | 25 fps, full speed |
| First location, with several characters | about 18.6 fps, 74 to 79% speed |
| House at night | about 12.5 fps, 50% speed |

The windows, language and aspect ratio were not identical, so treat it as an indication. The gap is so large that it doesn't matter. "Native" was about ten times slower than a mature emulator on the name entry screen.

## What I tried

1. **Making the software rasterizer faster.** NEON interpolation of colours and texels, early depth rejection, page-based texture reads, reuse of identical draws. Each one was measurable alone and small in total.
2. **NEON versions of the hottest VU1 programs.** Five programs were about 94% of the vector time. The three hottest got 25 to 29% faster.
3. **Compute shaders that reproduce the PS2 graphics chip.** Correct to the byte, and often slower than the CPU for small batches, because the game keeps switching between passes and every switch needs a round trip through memory. In the playable location, zero batches qualified.
4. **Ordered tile lists for three passes at once.** This cut the predicted CPU and GPU interruptions from 1,789 to 54 over eight fields in one test scene. It made the body editor about 20% faster and did nothing in the actual game.
5. **Drawing the triangles directly with deko3d.** This is the part that worked. A full captured neighbourhood lot, 111,484 triangles and 102 materials at 640x448, draws in about 4.3 ms. A live scene from the running game, 53,366 triangles, drew in 4.2 ms. It is a separate offscreen test and never replaced the game's own renderer. In that live scene 30,974 triangles were rejected because their state wasn't supported yet, so the floor and the light beams were missing, and collecting the triangles took another 39 ms of CPU time.

## What I learned

- **Static recompilation fixes the part that wasn't slow.** The main processor code was about 12 ms per field on the name entry screen. The cost is in the vector units and the graphics chip, which still have to be emulated.
- **The Switch GPU is not the problem.** It draws the scene in about 4 ms. Getting the data to it in the right form is the problem.
- **Measure a real gameplay scene first.** I spent too long improving the name entry screen because it was easy to reach. The gains there meant nothing in the game.
- **Benchmark an emulator on day one.** It tells you what the hardware can do.
- **I haven't proved that it's impossible.** I measured the limit of this implementation, not of the console.

If I started again I would collect triangles right after the vector unit and draw them on the GPU from the first day, and I would rewrite the vector programs by hand instead of translating them.

## Where things are

| Path | What |
|---|---|
| `switch/host.cpp`, `input.cpp`, `audio.cpp`, `map.hpp` | Startup, controls, sound, button mapping |
| `switch/vu_arm.inc`, `vu_bodies.cpp` | NEON vector unit math |
| `switch/pal_gpu.inc`, `stq_gpu.inc`, `scene_gpu.inc` | Compute shader paths inside the game |
| `switch/world*.hpp`, `world*.inc`, `world.py` | Direct drawing with deko3d and the live comparison |
| `runtime/src/gs/raster.cpp` | Software rasterizer with the NEON paths |
| `runtime/src/sims_*.cpp`, `scripts/ganci_*.py` | Game-specific hooks for touch, camera and widescreen |
| `switch/tests` | Tests that run on a Mac without the game |

```sh
make -C switch test
```

This is the only command I promise works from a clean clone, on an Apple Silicon Mac. Building the full program needs devkitA64 with libnx or my local toolchain, plus game code that you translate from your own disc, and the build scripts still assume my folder layout.

## Status and license

Abandoned. I'm not planning fixes, but forks are welcome. MIT, like the base project, see [LICENSE](LICENSE).
