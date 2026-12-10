# Changes

The development history of `v32pi`, newest first. The current behaviour is described in `README.md` and `docs/`.

## 20261210-dev: first boot on a Pi 5

- **Works on hardware** (Pi 5, DVI monitor reporting 640x480 at 60 Hz): BIOS logo and the Space Invaders++ title
  screen, correct colours and aspect (picture at x1 with 60 black rows above and below). No input, sound or
  storage yet.

- First hardware run (Pi 5, Arm 15.3 build): boots, runs the BIOS and Space Invaders++ to the title menu. Needs
  `framebuffer_depth=32` and `framebuffer_ignore_alpha=1` in `config.txt` (docs/PI-BUILD.md).
- The kernel now creates the frame buffer at the display's own size and scales the picture by a whole number,
  centred with black bars, instead of asking for 640x360 (which showed 480 rows, stretched, with the second page of
  the double buffer visible at the bottom).
- First version of that crashed at start (purple/black stripes, ACT LED dark): a `memset` over the frame buffer.
  Everything written to the frame buffer is now plain aligned 64-bit stores (`FbStore`, `FbClear`); no `memset` or
  `memcpy` on that memory (the AArch64 versions use DC ZVA and wide accesses, which fault on non-cacheable memory;
  suspected cause, not yet confirmed). The buffer size is checked and the kernel logs it.

## 20261203-dev: Pi 5 measurements, bare-metal milestone 1

- Measured on a Raspberry Pi 5 under Linux at 1.5 GHz (docs/DESIGN.md): Space Invaders++ takes 3.5 ms per frame on
  one core and 1.25 ms with 4 bands; the 9-layer worst case 16.5 ms on one core and 4.4 ms with 4 bands.
- `pi/`: the Circle kernel for milestone 1 (frame buffer on HDMI, vsync, embedded BIOS and optional cartridge),
  `pi/install.sh`, docs/PI-BUILD.md. Untested on hardware.
- A cartridge path that cannot be opened is reported as such.
- docs/PI-BUILD.md: toolchain requirements (Arm `aarch64-none-elf` 15+, no `--libcxx`, GNU getopt and bash 4 on
  macOS, submodules) and a troubleshooting table from the first real build. First successful build on macOS (Arm 15.3, Pi 5, no
  `--libcxx`, `--kernel-max-size 8`): 3.9 MB image.

## 20261203-dev: rotated quads, screen bands, comparison with the desktop emulator

- **Rotated quads:** each row's covered span is found directly (three divisions per row, no per-pixel inside test),
  the edge functions and the texture coordinates are stepped incrementally. A 4-quad full-screen rotation went from
  about 21 ms to 11 ms (float reference 21 ms). Texture coordinates now step in double, so a sample within about
  2e-3 texel of a texel edge may land on the other side than in the float reference; the diff test excuses those
  (both are within their own error there).
- **Screen bands:** `Rasterizer::SetTarget/SetBand`, `inc/v32frame.hpp` (`FrameList`: record a frame's commands,
  replay them per band). Each core replays the whole frame into its own rows of one buffer. `v32pi --bands N`
  does it on N threads; `tests/band_test.cpp` checks 1 to 8 bands (some on real threads) against one rasterizer,
  pixel for pixel, and the boot hashes are the same with 3 bands. `make bench` has a bands column.
- **Makefile:** `make archive`, `version` and `clean` no longer need ComputerSoftware.
- **Desktop emulator comparison** (docs/DESIGN.md, `tools/compare_shots.py`): logo and menu agree within one level.

## 20261203-dev: faster rasterizer

- **Rectangle path.** Quads that are axis-aligned in position and texture (sprites, glyphs, tiles, clears, zooms,
  mirrors) are drawn from per-column and per-row texel tables built in integers with a stepper (no division per
  pixel). Blending is integer, with fast paths for opaque, transparent and untinted texels. Output on the BIOS
  boot and on Space Invaders++ is bit-identical to before (golden hashes unchanged); a whole host frame, CPU
  emulation included, went from about 2.6 ms to 1.4 ms. `make bench`: sprites and tiles 8 to 12 times faster,
  the 9-layer worst case 5 times, rotated quads 1.3 times.
- **Float reference kept** as `tests/ref_raster.hpp`, with `tests/raster_diff_test.cpp`: random copies, scaled and
  mirrored rectangles and rotated quads agree on coverage and texels, and on blending within one level.

## 20261203-dev: first host version

- **Console logic on raw storage.** `patches/console-storage.patch` replaces `fstream` in ConsoleLogic with a
  `Storage` interface (`LoadBios`, `LoadCartridge`, `CreateMemoryCard`, `LoadMemoryCard` take a `Storage&`).
  Cartridges and memory cards may sit at the start of a larger device; the BIOS stays exact. Applies with
  `patch -p0` from the ComputerSoftware root, to the current vircon32/ComputerSoftware ConsoleLogic.
- **Software rasterizer** `inc/v32raster.hpp`: OpenGL fill rules, nearest sampling, alpha/add/subtract blend,
  multiply colour, blended clear.
- **Host harness** `bin/v32pi`: embedded BIOS (`.incbin`), cartridge and card from files or devices, input
  script, PPM frame and WAV dumps, `--hash` for tests, `--fixed-clock` for repeatable runs.
- **Tests**: rasterizer (fill rule with random shared-corner grids, exact copy, blending), storage (memory card
  and cartridge on oversize devices, truncated and blank media refused), BIOS boot golden hashes, determinism,
  card image creation/reload/damage. `V32_CART=file make test` plays a cartridge.
- **Build**: Makefile and CMake (the same results). Checked with the BIOS and Space Invaders++.

## USB input (unverified on hardware)
- `inc/v32input.hpp` + `tests/input_test.cpp`: pad/keyboard -> console control mapping, host-tested.
- `pi/kernel.*`: USB host started at boot (non-fatal if it fails), plug-and-play polled every 16 frames; first "upad" gamepad and "ukbd" keyboard are picked up, state copied under a sequence counter, console controls changed only on edges.
- Diagnostic overlay (top-left, ~3 minutes, F1 toggles): row 1 raw button bits 0-15, row 2 four axis directions + 8 hat cells, row 3 the 11 console controls (Left Right Up Down Start A B X Y L R).
- Keyboard: arrows, Enter/Space = Start, Z=A, X=B, A=X, S=Y, Q=L, W=R.

## 20261210-dev: input mapping from measurements
- iNNEXT SNES pad raw buttons measured: bit0 X, 1 A, 2 B, 3 Y, 4 L, 5 R, 8 Select, 9 Start (matches the SDL controls.xml). `RawMap` corrected.
- D-pad: nothing lit with axes 0/1 assumed. The pad's report describes five axes (X, X, Y, Z, Rz); d-pad now read from axes 1 and 2 when five are present (a guess; overlay shows every axis, low/high, to confirm).
- Overlay: stays while there is input (hides after 60 s idle), Select or F1 toggles it; new rows show all axes, hats, and the first two keyboard key codes as bits.
- `rebuild` script added.

- D-pad measured: five axes, d-pad on axes 3 (left/right) and 4 (up/down); axis 0 sits at 0 constantly. Buttons all confirmed.

## HDMI sound (unverified on hardware)
- `pi/kernel.*`: `CHDMISoundBaseDevice` at 44.1 kHz stereo 16-bit, 200 ms queue, drained by DMA. Each frame's 735 samples go into the queue; a full queue drops that frame's samples. Three frames of silence prime it before Start. Serial log every 300 frames: queue fill, lowest fill, dropped frames.
- Needs a monitor/TV that accepts HDMI audio; DVI input (or an HDMI-DVI adapter) has no audio path.
