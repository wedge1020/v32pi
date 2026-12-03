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
    ./configure -r 5 -p aarch64-none-elf-        # Pi 5;  -r 4 for a Pi 4;  see ./configure -h
    make

`-p` is your cross compiler's prefix (an Arm GNU toolchain "aarch64-none-elf", which has a C++ library, works;
otherwise add `--libcxx`). Circle's own `doc/stdlib-support.txt` explains the options. If the kernel does not fit,
add `--kernel-max-size 8`.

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

## What to expect, and what to report back

- The green ACT LED blinks 3 times when the kernel starts.
- HDMI shows the Vircon32 logo; with an embedded cartridge it continues to the game's title screen; without one the
  BIOS says there is no cartridge.
- On the serial console (3.3 V UART on the GPIO header, or the Pi 5's debug connector, 115200 baud) every 300
  frames: average and worst microseconds per frame and the measured frames per second (60 if the vertical sync
  paces it; much higher if it does not, which is also useful to know).
- If the screen stays black: whether the LED blinked, and any serial output.

Circle is GPLv3, so an image that contains it is distributed under the GPL.
