# Media: BIOS, cartridge, memory card

## BIOS

Compiled into the program image (`.incbin` of `StandardBios.v32`), so it changes only when the program is
rebuilt. It is read through a `MemoryStorage`, and `LoadBios` stays strict: the image must be exactly the
size its header declares.

## Cartridge

A normal `.v32` file, written **as it is at byte 0 of the device**: `dd if=game.v32 of=/dev/sdX bs=1M`.
No partition table, no filesystem.

- The device may be larger than the image. The loader needs the device to be **at least** as big as the
  header says (the file loader of the desktop emulator wanted exactly that size; a raw device never is).
  Bytes after the image are ignored.
- The loader reads the cartridge once, front to back, into RAM (program, textures, sounds). After
  `LoadCartridge` returns, the stick is no longer used. (Plan: the Pi build can therefore treat the cartridge
  stick as removable after loading.)
- Detection: a cartridge starts with the signature `V32-CART`. A stick that does not is not a cartridge.

## Memory card

An 8-byte signature `V32-MEMC` followed by the 1 MiB of card memory (262,144 words): 1,048,584 bytes, at
byte 0 of the device, or a regular file of exactly that size in the host harness.

- `LoadMemoryCard` requires the storage to be **at least** that large and the signature to be right.
  A blank or foreign device is **refused, never formatted implicitly**: formatting writes over whatever
  is there. (The host harness formats only a NEW or empty image file.) How a Pi would offer to format a
  device is open.
- The storage stays linked while the card is loaded. `SaveMemoryCard` rewrites the 1 MiB in place;
  `WasMemoryCardModified` says when the console changed it. A raw device is written in whole sectors,
  so the front end should save on a short delay after the last change, not on every write, and never
  while the console is writing it.

## Telling the devices apart

Two sticks come up in whatever order USB enumerates them. Identify them by content, not by order: the
first 8 bytes are `V32-CART` or `V32-MEMC`.

## On the Pi (milestone 3)

At power on the kernel waits up to 8 seconds for USB sticks (2 seconds after the cartridge shows up, or as soon as
both are there), top-left of the screen: green square = cartridge found, blue = memory card found, white bar = time
used, yellow = loading. Each stick is identified by its first 8 bytes, whatever order USB lists them in:
`V32-CART` is the cartridge, `V32-MEMC` the memory card.

Write a cartridge (macOS; replace N with the disk number from `diskutil list`; this erases the stick):

    diskutil unmountDisk /dev/diskN
    sudo dd if=V32Racer.v32 of=/dev/rdiskN bs=1m

Make a memory card stick: either zero its first 2 MiB once and the Pi formats it by itself at the next boot,

    diskutil unmountDisk /dev/diskN
    sudo dd if=/dev/zero of=/dev/rdiskN bs=1m count=2

or leave the stick as it is and hold **L + R + Start** on the pad (or **Q + W + Enter** on the keyboard) while
powering on: a stick that is neither a cartridge nor a card is then formatted as the memory card (this erases it).
Without that, a stick with other contents is never touched.

If no cartridge stick is found, a cartridge baked into the image (`CART=file ./rebuild`) is used, else the BIOS starts
without one. The cartridge is read once, front to back; a 250 MB cartridge takes a few seconds to load (yellow
square, black screen). After loading the cartridge stick is no longer used.

The memory card is written 2 seconds after the console first changes it (not on every write); the write blocks the
console for a moment, which can be heard as a short gap in the sound. Do not remove the card stick while playing.
Not done yet: inserting a stick after power on.

## Where the memory card lives (milestone 3, order of preference)
1. A separate stick holding a card image (or a blank stick, or any stick with L+R+Start held at power-on: it is formatted).
2. The **last 2 MiB of the cartridge stick**, if no card stick is present. Nothing to prepare: with a blank area there it is made
   automatically; otherwise hold L+R+Start (keyboard Q+W+Enter) at power-on once. The cartridge is written from byte 0, so they never meet.
   Needs a stick bigger than the cartridge by a few MiB (a 16 GB stick is plenty).
3. A card in RAM. Games that read the card at start-up (V32Racer does, without checking that one is connected) then still run;
   nothing is kept after power off.
