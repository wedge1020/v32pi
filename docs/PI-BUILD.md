# Building the bare-metal image (milestone 1)

Milestone 1 boots, runs the console core with the embedded BIOS (and, if you give one, an embedded cartridge),
draws with the software rasterizer into a 640x360 frame buffer on HDMI, paced by the vertical sync, and prints
timing to the serial console. **No input, no sound, no USB storage yet** (milestones 2 and 3). It is untested on
hardware when this was written: the first thing to find out is whether it shows a picture.

## 1. circle-stdlib

The core uses `std::string`, `std::vector` and `<fstream>` headers, so the kernel is built inside
[circle-stdlib](https://github.com/smuehlst/circle-stdlib) (Circle plus newlib plus a C++ library):

    git clone --recursive https://github.com/smuehlst/circle-stdlib.git
    cd circle-stdlib
    ./configure -r 5 -p aarch64-none-elf- --aarch64 --kernel-max-size 8   # Pi 5;  -r 4 for a Pi 4;  see ./configure -h
    make

`-p` is your cross compiler's prefix. Use Arm's **GNU toolchain `aarch64-none-elf`, version 15 or later**: it brings
its own C++ library, so `--libcxx` is not needed (it triggers a long LLVM build). Confirmed 2026-12-03: macOS,
Arm GNU Toolchain 15.3.Rel2, Pi 5, no `--libcxx`: circle-stdlib and v32pi both build, `kernel_2712.img` is 3,892,808
bytes (4,135,720 with libc++). Circle's own `doc/stdlib-support.txt` explains the options.
`--kernel-max-size 8` (megabytes; the default is 4, `KERNEL_MAX_SIZE=0x400000`) is recommended from the start: the
embedded BIOS and cartridge use most of 4 MB, and an overflow shows up as a linker region error. Changing it means
cleaning and rebuilding circle-stdlib.
Give `--aarch64` explicitly; automatic detection depends on the compiler named by `CC`.

Do not use a distribution's native compiler (Debian's `aarch64-linux-gnu-`): it has no bare-metal C++ library, so
you would need `--libcxx`, and that fails (see Troubleshooting).

## Troubleshooting the toolchain and host setup

These all came up on the first real build. Each looks like a problem with the project but is not.

| What you see | Cause | Fix |
|---|---|---|
| `Circle sub-module not found` | `git clone` without submodules | `git submodule update --init --recursive` |
| `mapfile: command not found` (macOS) | `configure` needs bash 4+; macOS has 3.2 | `brew install bash`, run `/opt/homebrew/bin/bash ./configure ...` |
| `configure` prints `RASPBERRYPI=1`, `TOOLPREFIX=arm-none-eabi-`, `checking target system type... arm-none-circle`, and a "Remaining arguments" list that holds your options (macOS) | macOS's BSD `getopt` cannot parse GNU long options, so every option is ignored and you silently get a 32-bit Pi 1 build | `brew install gnu-getopt`, then `export PATH="/opt/homebrew/opt/gnu-getopt/bin:$PATH"` for `configure` **and** `make` |
| `configure` uses `arm-none-eabi-gcc` | the 32-bit toolchain is the first one found, or `CC`/`CXX` are set in your environment | `-p aarch64-none-elf-`, `--aarch64`, and run `env -u CC -u CXX ./configure ...`; check `target system type... aarch64-none-circle` |
| `makeinfo` not found during newlib | texinfo missing | `apt install texinfo` / `brew install texinfo` |
| `aarch64-none-elf-gcc ... not found in the PATH` at the libc++ step | the libc++ CMake toolchain file hardcodes that prefix | install the real `aarch64-none-elf` toolchain (do not rename a native one) |
| libunwind: `sys/syscall.h: No such file` | a Linux-hosted compiler predefines `__linux__` | same: use the bare-metal toolchain |
| libc++: `Libc++ only supports GCC 15 and later`, then walls of errors about `__is_const`, `__decay`, `__builtin_operator_new` | `--libcxx` fetches current LLVM libc++, which needs GCC 15 or clang | use the Arm toolchain 15+ without `--libcxx` |
| `cd: .../build/circle-newlib: No such file` | `build/` was deleted | `mkdir -p build/circle-newlib` (`configure` expects the folder to exist; clean it out instead of deleting `build/`) |
| `../../Config.mk: No such file` in `samples/v32pi` | circle-stdlib not configured, or v32pi built outside `samples/` | `./configure` and `make` in circle-stdlib first; build only as `samples/v32pi` |

To start a configuration again: `make mrproper` (or remove `build/circle-newlib`, then `mkdir -p` it again), then
`./configure` again. A wrong first `configure` leaves cached choices behind.

Checks that save time: `aarch64-none-elf-gcc --version` prints 15 or later; the `configure` output says
`target system type... aarch64-none-circle` and `checking for gcc... aarch64-none-elf-gcc`.

## 2. v32pi

    sh pi/install.sh ~/circle-stdlib ~/ComputerSoftware [StandardBios.v32] [SpaceInvaders.v32]
    cd ~/circle-stdlib/samples/v32pi && make

or in one step from the v32pi directory: `make pi CIRCLE_STDLIB=~/circle-stdlib CS=~/ComputerSoftware CART=~/SpaceInvaders.v32`.
`make` only works in `circle-stdlib/samples/v32pi` (it needs `../../Config.mk`, which circle-stdlib's `./configure`
creates); running it inside this project's `pi/` directory stops with that message.

`install.sh` copies the kernel sources, the rasterizer headers, the console core (patched with
`patches/console-storage.patch`) and the BIOS (and cartridge) into `samples/v32pi`. Run it again after changing
anything in v32pi. The result is `kernel_2712.img` (Pi 5) or `kernel8-rpi4.img` (Pi 4, 64-bit) in that directory.

## 3. SD card

A FAT32 card with the Raspberry Pi firmware files, `config.txt` for 64-bit Circle and the kernel image, as for any
Circle program (`libs/circle/boot/Makefile` downloads the firmware; `libs/circle/boot/config64.txt` is the
`config.txt`; a Pi 5 also needs the overlay file named in Circle's changelog for its chip stepping). Add
`kernel=` to `config.txt` if the image name is not the default for your model.

**Pi 5 `config.txt`: remove the `#` from `framebuffer_depth=32` and `framebuffer_ignore_alpha=1`** (they are
commented out in Circle's `config64.txt`, under `[pi5]`). Without them the Pi 5 firmware gave a 16-bit frame
buffer on the first hardware test (2026-12-10): colours yellowish, picture twice as wide as the screen, dark
stripes. With them the colours and width are right.

The kernel uses the display's own size for the frame buffer (a 640x360 surface is not honoured: the firmware
showed about 480 rows, stretched, with the other half of the double buffer visible below the picture). It scales
the 640x360 picture by the largest whole number that fits and centres it with black bars: 3x on a 1920x1080 or
1920x1200 display, 2x on 1280x720. The serial log line at startup gives the frame buffer size, depth, pitch and the
scale chosen.
On the first working run the display reported 640x480 (an older DVI monitor), so the picture is 640x360 at x1 with
60 black rows above and below. A larger native mode can be forced in `config.txt` with `hdmi_group` and `hdmi_mode`
if wanted (untested here).

## What to expect, and what to report back

- The green ACT LED blinks 3 times when the kernel starts.
- HDMI shows the Vircon32 logo; with an embedded cartridge it continues to the game's title screen; without one the
  BIOS says there is no cartridge.
- On the serial console (3.3 V UART on the GPIO header, or the Pi 5's debug connector, 115200 baud) every 300
  frames: average and worst microseconds per frame and the measured frames per second (60 if the vertical sync
  paces it; much higher if it does not, which is also useful to know).
- If the screen stays black: whether the LED blinked, and any serial output.

Circle is GPLv3, so an image that contains it is distributed under the GPL.

## 4. Input
Plug a USB gamepad or keyboard into the Pi before or after boot. For the first three minutes a grid of squares shows in the top-left corner (F1 on a keyboard toggles it): row 1 = raw button bits 0-15, row 2 = axis left/right/up/down then hat cells, row 3 = the 11 console controls. Unknown pads use a guessed SNES-style table in `inc/v32input.hpp` (`RawMap`); correct it from what the grid shows.

## 5. Sound
Sound goes out over HDMI (44.1 kHz stereo). The monitor must accept HDMI audio and have speakers or a headphone jack; a DVI port cannot carry sound. Alternatives (USB audio adapter, I2S DAC) are planned.

## 6. Multicore rendering (needs a circle-stdlib rebuild)
The picture is drawn by cores 1-3 (one band of rows each) while core 0 runs the console. Circle only includes its
multicore support when it is built with `ARM_ALLOW_MULTI_CORE`, so configure circle-stdlib once more, with the extra
option, and rebuild everything (the option changes every Circle library):

    cd ~/src/projects/circle-stdlib.git
    make mrproper
    mkdir -p build/circle-newlib
    export PATH=/opt/homebrew/opt/gnu-getopt/bin:$PATH      # macOS: GNU getopt, see section 1
    ./configure -r 5 -p aarch64-none-elf- --aarch64 --kernel-max-size 8 -o ARM_ALLOW_MULTI_CORE
    make -j4
    make -C libs/circle/lib/sound                            # if libsound.a is not there

Then `./rebuild` as before. The serial log (and, without serial, the overlay) says whether the workers started. Without
the option the kernel still builds and runs, drawing on core 0 like before.

Overlay numbers, top to bottom: fps, console µs per frame (core 0), µs core 0 waited for the workers, busiest worker µs
per frame, worst frame µs, sound frames dropped, lowest sound queue fill, CPU MHz.
