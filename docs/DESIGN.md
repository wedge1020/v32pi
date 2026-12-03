# v32pi design

Facts below were read from the sources of ComputerSoftware and Circle, or checked by the tests. What has not
been tried (everything on the Pi) is marked **untried**.

## Shape

```
          +----------------------------- program image (Circle kernel, one binary) ----------------------+
power --> |  BIOS (.incbin)     ConsoleLogic (patched)          front end (Circle)                         |
          |       |                  |  video callbacks  --> v32raster --> frame buffer --> HDMI           |
          |       +--> V32Console <--+  audio: 735 samples/frame --------> HDMI sound (44.1 kHz)          |
          |                          |  gamepad ports <---- USB gamepad / v32kbd / v32mouse logic          |
          |   cartridge, card: Storage <--- raw USB mass-storage devices (byte offset Read/Write)          |
          +------------------------------------------------------------------------------------------------+
```

The console logic (`DesktopEmulator/ConsoleLogic`, about 5,800 lines of C++11) has no SDL, OpenGL or OpenAL
in it. It reaches the outside through `Callbacks` (clear, draw quad, set blend / multiply colour, select /
load / unload texture, log, throw) and a few calls: `RunNextFrame`, `GetFrameSoundOutput`,
`SetGamepadControl`, `Load*`. v32pi supplies those.

## What is changed in ConsoleLogic (`patches/console-storage.patch`)

Only file access. `fstream` and the path wrappers are gone; `LoadBios`, `LoadCartridge`, `CreateMemoryCard`
and `LoadMemoryCard` take a `Storage&` (size, read at offset, write at offset). `StorageStream` stands in for
the few `fstream` calls the loaders used, so the loading code itself is untouched. Two checks were relaxed
because a raw device is bigger than its image: a cartridge and a card need the device to be at least as large
as declared, not equal. See `docs/MEDIA.md`. The object files of the patched core contain no iostream symbols
(checked with `nm`), which is the point: no C++ stream library is needed on the Pi.
`std::string`, `std::vector`, exceptions and `to_string` are still used, so the Pi build needs a C++ library:
circle-stdlib (newlib plus libstdc++) is the usual route. It is not part of Circle itself. **Untried.**

## Video

Circle's `addon/vc4` is a port of the VideoCore IV userland (Pi 1 to 3, 32-bit) and has nothing for the Pi 4's
V3D GPU, and the Pi 5's frame buffer support is marked "limited" in Circle's README. So drawing is
done in software, by `inc/v32raster.hpp`:

- A quad is two triangles (0,1,2) and (1,2,3), vertices snapped to 1/256 pixel, samples at pixel centres,
  top-left fill rule in OpenGL window space, nearest-neighbour texture sampling with clamp, then
  `MultiplyColor * texel` blended (alpha, add, subtract). This follows the desktop emulator's OpenGL path as
  read from its source. `ClearScreen` is a full-screen quad of one white texel, blended with the *current*
  mode, as the desktop emulator does it.
- Tested: adjacent quads cover each pixel exactly once, unscaled quads copy exactly, blend arithmetic.
  **Not yet compared with the OpenGL emulator's pixels.** Next step for that: dump frames from the desktop
  emulator for the same cartridge and diff (`--dump` here writes the same 640x360 RGB).
- The console limits GPU work per frame to 9 x 640 x 360 pixels (about 124 M pixels/s at 60 fps, including its
  own penalties for scaling and rotation), so the worst case is bounded. A typical game draws a small part of
  that: the BIOS plus Space Invaders++ measure 8% of the GPU budget, about 120 quads and 280,000 pixels a frame.
- Two paths. **Rectangles** (axis-aligned in position and in texture: sprites, glyphs, tiles, clears, zooms,
  mirrors) compute the covered pixels and the texel of each column and row once per quad, in integers with no
  per-pixel division, then each row is a table lookup with opaque texels copied and transparent ones skipped.
  **Everything else** (rotation) goes through the triangle rasterizer. Blending is integer (exact rounding of
  the same arithmetic the float version did). The float rasterizer is kept as `tests/ref_raster.hpp`, the oracle
  of `tests/raster_diff_test.cpp`: on random copies, scaled and mirrored rectangles and rotated quads, the
  covered pixels and the sampled texels are identical, and blending agrees within one level. The one exception
  is a sample within about 2e-3 texel of a texel edge: the integer path computes it exactly, the float
  reference does not (it loses about 5e-5 texel), and real GL hardware will not be exact there either, so
  pixel comparison with the desktop emulator should expect a few such pixels in scaled sprites.
- Measured on an x86 PC with `make bench` (a Pi 4 core is several times slower; **not measured there**):

  | scene, per frame | pixels | float | fast |
  |---|---|---|---|
  | 150 glyphs 16x24, 1:1 | 57,600 | 1.5 ms | 0.13 ms |
  | a full screen of 16x16 tiles | 230,400 | 6.3 ms | 0.8 ms |
  | 9 layers 640x360, alpha (the console's maximum) | 2,073,600 | 60 ms | 12 ms |
  | 4 rotated quads of about 640x360 | 646,442 | 22 ms | 17 ms |

  After the rotated-path rewrite (spans, incremental edges and texture coordinates): rotated quads 11 ms (float 21 ms).
  With the frame split into screen bands on 2 host threads: 9 layers 8 to 10 ms, rotated 7 ms (noisy, 2 shared cores).

  Raspberry Pi 5 under Linux (1.5 GHz, `tools/pi-linux-check.sh`): the same scenes take 0.39 ms (glyphs), 1.7 ms
  (tiles), 16.5 ms (9 layers alpha), 29.5 ms (9 layers tinted), 10.6 ms (rotated) on one core and 0.25, 0.5, 4.4,
  7.5 and 2.9 ms on 4 bands (3.8x). Space Invaders++, whole frame: 3.5 ms on one core, 1.25 ms on 4 bands. `-O3`
  made no difference. A Pi 4 core is slower than a Pi 5 core (not measured).

  Ordinary frames are cheap. The console's own maximum (9 full-screen layers) and full-screen rotation are not
  yet cheap enough for a 16.7 ms frame even here; the benchmark texture has random alpha, which is the worst
  case for the opaque/transparent branches. Still to do: NEON for the copy and blend loops (needs a Pi or an ARM emulator to test; none here), and the Circle
  multicore glue that runs `FrameList::Replay` per core.
- Output: 640x360 does not fit a standard HDMI mode. Plan: ask for 1280x720 and scale by 2 while writing the
  frame buffer, with a virtual height of twice that for page flipping and `WaitForVerticalSync`. **Untried.**

## Audio

The SPU produces 735 stereo samples per 60 Hz frame (44.1 kHz). Circle's `CHDMISoundBaseDevice` accepts
44,100 Hz on the Pi 4 in its source, so no resampling. Pacing: run one console frame per vertical sync and
keep a small ring buffer in front of the sound device; the display (60.00 Hz nominal) and 44,100 / 735 are
not the same clock, so the ring needs an occasional extra or dropped frame of samples. **Untried.**

## Input

- USB gamepads: `CUSBGamePadDevice` with a status handler, mapped to the 11 console controls.
- v32io: the Pico firmware devices already present themselves as USB gamepads and need nothing special except
  that every button is read raw. Natively, `CUSBKeyboardDevice` and `CUSBMouseDevice` can drive the same
  gamepad-bit protocol the v32io DesktopEmulator patches use (`v32kbd`, `v32mouse`), so the in-console `v32io`
  libraries work unchanged with no extra hardware. xHCI is supported for the Pi 4's USB-A ports.

## Media

Raw images on USB mass storage (`CUSBBulkOnlyMassStorageDevice` has byte-offset Seek/Read/Write/GetSize), no
filesystem. See `docs/MEDIA.md`. The BIOS is embedded.

## Memory

A maximum-size cartridge is bigger than most Pi 4s: up to 256 textures of 1024x1024x4 bytes (1 GiB), up to
1 GiB of sound, up to 512 MB of program. Circle's default heap is below 1 GB; large allocations need
`HEAP_HIGH`/`HEAP_ANY` and a 4 or 8 GB board with a 64-bit build. Ordinary games are far smaller.
**Untried.**

## Order of work

1. (done) Host harness: console logic on raw storage, software rasterizer, BIOS embedded, tests.
2. Pixel comparison with the desktop emulator; the rotated path and NEON; multicore bands.
3. Pi skeleton under `pi/`: Circle + circle-stdlib, frame buffer, embedded BIOS to the boot screen.
4. Sound, vsync pacing, USB gamepad, USB storage.
5. Measure on the Pi 4; multicore tile rendering if needed.
6. Native v32kbd / v32mouse, then Pico gamepads.

## Not decided

How the Pi would ever format a blank memory card stick; when to save the card (see `docs/MEDIA.md`); hot swap
of the sticks while running; whether a Pi 5 build is worth it (Circle supports it, but with no GPU path it
only adds CPU headroom).


## Checked against the desktop emulator (2026-12-03)

Full-screen macOS screenshots of the DesktopEmulator (BIOS logo, Space Invaders++ menu, gameplay) were compared with
v32pi frames. A full-screen capture is the 640x360 picture stretched over the whole screen, so a nearest resize back
to 640x360 recovers it. macOS tags the capture as Display P3, so the v32pi pixels are converted from sRGB to P3
before comparing (the logo bar 102,255,0 becomes 146,252,77, which is what the screenshot holds).

- **Logo and menu:** every lit pixel agrees within one level after the conversion (menu 23,955 pixels, max
  difference 0.4; logo 10,573 pixels, max 0.6), and the silhouettes agree exactly except 6 pixels in the logo.
  The menu title animates; it matches at the frames where it has the same phase.
- **Gameplay:** the bunkers and score row differ by 388 pixels, the same count in v32pi and v32sim, which is the
  damaged bunker of a game that had been played, not drawing.
- **Window screenshots** (not full screen) are scaled 4x with the window frame, and need the offset found by hand
  (about x=112, y=139 in a 2784x1728 capture); the full-screen route is easier.
- Not yet covered: rotated quads, additive and subtractive blending, tinted multiply colours. They need a cart that uses them.
- `tools/compare_shots.py SHOT.png frame.ppm` does the comparison.
