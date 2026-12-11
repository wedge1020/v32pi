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
- pi/Makefile: link Circle's libsound.a (HDMI sound classes live there); clear error if it is not built.
- Overlay now also shows six numbers under the grid (updated every 300 frames): fps, emulation µs/frame, draw+copy µs/frame, worst frame µs, sound frames dropped, lowest sound queue fill (frames).

## Measured at 1080p, ×3 (1920x1080 drawn): 32-37 fps; emulation 7.4 ms, draw+copy 20.5 ms/frame
- Frame buffer writes are the bottleneck (~0.4 GB/s). Drawn area is now capped at 1280x720 (scale 2 at 1080p, black borders around).
- Sound statistics: queue fill was reported inverted (free instead of waiting frames); fixed. The old "lowest 8085 free" meant at most ~735 frames waiting, i.e. the queue was near-empty: audio was starving because of the low frame rate.

## 1280x720 measured: 52-53 fps; emu 7.0-7.3 ms, draw 9.6 ms, worst 17.4-17.7 ms, 22 sound frames dropped
- Just over the 16.7 ms budget: some frames miss a vsync, so sound starves (queue went empty). 
- FbStore now uses 128-bit STP (two general registers) when 16-byte aligned; OffX is a multiple of 4 pixels. Build with -DV32PI_NO_STP to go back to 64-bit stores if the display ever hangs (the earlier crash came from memset/DC ZVA).

## STP stores worked: draw 5.3 ms. But 63-77 fps and 796-896 sound frames dropped
- The firmware vsync wait does not block on Pi 5, so the loop ran faster than 60 fps (game too fast, sound queue full).
- Frame pacing added: with sound, wait until the audio queue has <= 3 frames of samples left (audio clock = exact 44.1 kHz); without sound, a 16667 us timer deadline.
- CPU raised to max clock (CCPUThrottle, CPUSpeedMaximum); clock printed in the overlay.
- Overlay numbers now 8: fps, emulation us, of which rasterizer us, draw+copy us, worst us, sound frames dropped, queue low, CPU MHz.

## Two-core pipeline (unverified on hardware)
- Single rasterizer on core 0 replaced by: core 0 records each frame's commands (SW::FrameList, two lists), cores 1-3 replay them into one band of rows each of a shared picture and convert/scale their rows into the frame buffer page. Core 0 waits for the previous frame's workers, draws the overlay, flips, then submits the next frame. One frame of extra latency.
- Texture load/unload callbacks flush (render and wait) first, because recorded commands hold texture pointers.
- Needs `-o ARM_ALLOW_MULTI_CORE` when configuring circle-stdlib (docs/PI-BUILD.md section 6); without it, the same code renders on core 0 (Bands = 1).
- Overlay numbers: fps, console us, wait-for-workers us, busiest worker us, worst frame us, sound drops, queue low, MHz.

- `rebuild` script: `./rebuild` (v32pi only), `./rebuild full` (reconfigure + rebuild circle-stdlib with the options in the script, incl. ARM_ALLOW_MULTI_CORE), `./rebuild sound`; optional `SD=/Volumes/NAME` copies the image; paths overridable by environment.

## USB cartridge and memory card (unverified on hardware)
- `pi/usbstorage.h`: raw USB mass-storage stick as a V32::Storage (256 KiB read window, 64 KiB SCSI commands, read-modify-write for partial sectors).
- `CKernel::LoadMedia`: waits for sticks, tells them apart by signature, loads cartridge and card; an unknown stick becomes the card when blank or when L+R+Start / Q+W+Enter is held; card saved 2 s after the console modifies it. Embedded cartridge is only a fallback.
- `rebuild`: CART is empty by default (no baked-in cartridge); `CART=file ./rebuild` bakes one in.

## First USB-media test: no BIOS logo, power LED out (= halted), cartridge stick LED blinking steadily
- No serial adapter, so no way to see why. Added `pi/screenlog.h`: the logger now writes to the serial port AND the screen (top-left white 8x16 text, font generated by tools/mkfont.py). Everything is shown until the picture starts; afterwards only error/panic/exception/assert lines.
- USB storage: 32 KiB per command inside a 64 KiB-aligned window (a transfer never crosses a 64 KiB boundary); failed reads are logged with offset and result.
- Status squares moved to the top-right so they do not cover the text.
- "assertion failed uintptr pBuffer > MEM_KERNEL_END" (shown by the new on-screen log): Circle's xHCI driver only accepts DMA buffers outside the kernel image, i.e. in the heap. The USB read window is now malloc'ed (64 KiB aligned inside a bigger block) instead of a member of a static object.

## Tempest32K loads and plays from USB (user report); fixes after that test
- Boot messages vanished too fast: after a USB cartridge is loaded the kernel now waits 4 s with the log on screen, then wipes the log text from the screen (two lines of boot log were still visible in the black bars during play).
- Overlay: two more numbers, cartridge load time (ms) and read speed (KB/s).
- Memory card stick: an assertion failed when one was plugged in (text not yet known).

## Tempest32K from USB: working. Numbers (Space-less test): 60 fps, console 0.7 ms, wait 0.1 ms, busiest worker 3.3 ms, worst 5.6 ms, 0 drops, queue low 1488, 2400 MHz; load 174848 KB in 9183 ms = 19497 KB/s.
- The old 256 MB memory-card stick fails in Circle's xHCI enumeration ("xhcidev: Cannot set device address (-2)", then assertion XHCI_CMD_SUCCESS in xhciusbdevice.cpp:81). A device problem in Circle's driver cleanup, not the kernel. Tried: any combination of sticks, always that stick.
- rebuild: `NDEBUG=1 ./rebuild full` configures Circle without assertions so such a stick cannot halt the machine.

## Memory-card stick that cannot be written; heap log
- Photo: a stick that formatted once then timed out on every write ("umsd: TryWrite failed", "CSW transfer failed", 3 s per try).
  The kernel wrote the blank card through the console, whose error handler halts. Now: the blank card image is written by the
  kernel itself; the first failed transfer marks the stick dead (no more tries); card errors during load/save are logged, not fatal.
  Result: the game starts without a card (or stops saving after one failed save). A stick that fails writes is worn out: replace it.
- Heap free space (low/high) is logged before and after the cartridge load, to find out what V32Racer (258 MB) runs out of.

## V32Racer: heap is fine, the program stops itself
- Photos: heap free after the 258 MB load: low 427 MB, high 3071 MB (so not memory). Load 13.9 s (19.5 MB/s). Then the console's own BIOS
  error screen "INVALID MEMORY READ", IP 0x20025C02, instruction 0x4C24C000 (MOV), immediate 0x20025C01: the game reads cartridge
  ROM at a bad address. Not a Pi crash. Open: does it happen in the stock desktop emulator, and with a memory card present?
- The two start-up log lines ("frame buffer cleared", "sound running") stayed on screen: the screen is now cleared after them.

## Memory card always present; card at the end of the cartridge stick
- V32Racer's "invalid memory read": the game reads the memory card at start-up (`memcard.load(MC_FLAG)` in game.lua) without checking that
  one is connected; the stock emulator always has one. Without a card the console raises that error. Now a card always exists:
  separate stick, else the last 2 MiB of the cartridge stick (made automatically if blank, or with L+R+Start at power-on),
  else a RAM-only card.
- The log says which one is used. A worn-out card stick no longer matters for starting a game.
