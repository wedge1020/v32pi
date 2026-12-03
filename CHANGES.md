# Changes

The development history of `v32pi`, newest first. The current behaviour is described in `README.md` and `docs/`.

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
