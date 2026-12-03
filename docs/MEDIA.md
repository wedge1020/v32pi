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
