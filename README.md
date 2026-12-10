# v32pi — a bare-metal Vircon32 emulator

**Version:** 20261210-dev

`v32pi` is an emulator of the Vircon32 console meant to run with **no operating system**, on a Raspberry Pi
(a Pi 4 first), built on the [Circle](https://github.com/rsta2/circle) bare-metal framework. Apply power and
it runs the BIOS checks, then reads the cartridge from a USB stick and plays it. There is no menu and no
filesystem: the BIOS is part of the program image, and the cartridge and the memory card are **raw images**
at the start of USB devices.

It reuses the official console logic (`ConsoleLogic` of
[vircon32/ComputerSoftware](https://github.com/vircon32/ComputerSoftware)) unchanged except for one small
patch, and adds what a bare machine lacks: a software rasterizer for the GPU, a storage layer in place of
`fstream`, and (planned) the Circle front end for video, sound, USB input and the media.

## Status

| Part | State |
|---|---|
| Console logic on raw storage (`patches/console-storage.patch`) | done, tested |
| Software rasterizer (`inc/v32raster.hpp`) | done on the host; checked by fill-rule tests, **not yet compared pixel for pixel with the OpenGL emulator** |
| Host harness (`bin/v32pi`): BIOS embedded, cartridge and card from files or devices, frame and audio dumps | done |
| Raspberry Pi kernel (Circle: framebuffer, HDMI sound, USB gamepad/keyboard/mouse, USB storage) | **not started** (see `docs/DESIGN.md`) |
| Speed on a Pi 4 | **not measured**. On an x86 PC a whole game frame (CPU emulation and drawing) takes about 1.4 ms; the console's worst case (9 full-screen layers) still takes about 12 ms there (`make bench`) |

## Build and test (host)

You need a C++14 compiler, GNU make, `patch`, and a checkout of ComputerSoftware. It is never modified: its
`ConsoleLogic` is copied into `build/` and patched there.

```
make CS=/path/to/ComputerSoftware        # builds bin/v32pi (CS defaults to ../ComputerSoftware)
make test CS=...                         # unit tests, BIOS boot hashes, memory card tests
make bench CS=...                        # rasterizer timings on worst-case scenes
V32_CART=game.v32 make test CS=...       # also plays a cartridge you provide
```

or with CMake: `cmake -S . -B build-cmake -DCOMPUTERSOFTWARE_DIR=... && cmake --build build-cmake && ctest --test-dir build-cmake`.

`make patch-check` tells whether the patch still applies to the ComputerSoftware you have.

## Running a cartridge on the host

```
bin/v32pi --cart game.v32 --frames 1500 --press start@400+5 --dump 450,900 --out out
```

writes `out/frame_00450.ppm`, `out/frame_00900.ppm` and `out/audio.wav` (44.1 kHz stereo).

| Option | Meaning |
|---|---|
| `--cart IMAGE` | cartridge: a `.v32` file, or a device whose first bytes are the image (it may be larger) |
| `--card IMAGE` | memory card image; a file that does not exist (or is empty) is created and formatted. A device or file that is not a card is refused, never formatted |
| `--bios FILE` | use this BIOS instead of the embedded one |
| `--frames N` | number of 60 Hz frames to run (default 600) |
| `--press CTRL@FRAME[+HOLD]` | press a gamepad control (`left right up down start a b x y l r`) on gamepad 1 |
| `--dump F,F,...` | write these frames as PPM |
| `--hash` | print a hash of each dumped frame and of all the audio instead of writing a WAV |
| `--fixed-clock` | start the console clock at 2026-01-01 so runs are repeatable |
| `-v` | log the console, and per-second CPU/GPU load, to stderr |

## Layout

```
src/host/     the harness (main.cpp) and the file/device Storage class
inc/          v32raster.hpp (portable rasterizer), v32pi.h (the version)
patches/      console-storage.patch: ConsoleLogic reads and writes through a Storage, not fstream
tests/        raster_test, raster_diff_test, storage_test, bench, ref_raster.hpp (float oracle), run_tests.sh, golden/
docs/         DESIGN.md (architecture and the Pi plan), MEDIA.md (the raw image rules)
```

Design notes are in [docs/DESIGN.md](docs/DESIGN.md); the cartridge and card image rules in
[docs/MEDIA.md](docs/MEDIA.md); the history in [CHANGES.md](CHANGES.md).

## License

BSD 3-Clause, see `LICENSE`. Circle is GPLv3 (parts GPLv2): a Pi image that links it is governed by the GPL.


## Measuring on a Raspberry Pi running Linux

The host harness builds and runs on a Pi under Linux too, so the rasterizer, the bands and the whole console can be
timed on the real CPU before any bare-metal work:

    CS=~/ComputerSoftware CART=~/SpaceInvaders.v32 sh tools/pi-linux-check.sh > pi-report.txt

It prints the machine and clock, `make bench` at -O2 and -O3 (including the bands column for 4 cores), a real game
run with 1, 2 and 4 bands, and the test results. (Linux timing is a good guide, not the final number: bare metal has
no scheduler and no other processes, but the same memory system.)

## Bare metal

`pi/` holds the Circle kernel (milestone 1: BIOS and an optional embedded cartridge on HDMI); see docs/PI-BUILD.md.
