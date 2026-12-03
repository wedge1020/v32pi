#!/bin/sh
# Put the v32pi kernel sources, the patched console core, the rasterizer and the BIOS into a circle-stdlib tree.
#   sh pi/install.sh CIRCLE_STDLIB_DIR COMPUTERSOFTWARE_DIR [BIOS.v32] [CART.v32]
# then:  cd CIRCLE_STDLIB_DIR/samples/v32pi && make
# CART.v32 is optional: with it the cartridge is baked into the image too (milestone 1 has no USB storage yet).
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
std=${1:?circle-stdlib directory}; cs=${2:?ComputerSoftware directory}
bios=${3:-$cs/DesktopEmulator/Data/Bios/StandardBios.v32}; cart=${4:-}
[ -d "$std/samples" ] || { echo "$std is not a circle-stdlib directory (no samples/)"; exit 1; }
[ -f "$std/Config.mk" ] || echo "warning: $std/Config.mk is missing: run ./configure in $std (and make) before building v32pi"
d="$std/samples/v32pi"
rm -rf "$d"; mkdir -p "$d/stage/DesktopEmulator" "$d/inc"
cp "$here"/pi/Makefile "$here"/pi/*.cpp "$here"/pi/*.h "$d/"
cp "$here"/inc/*.hpp "$here"/inc/*.h "$d/inc/"
cp -R "$cs/DesktopEmulator/ConsoleLogic" "$d/stage/DesktopEmulator/ConsoleLogic"
cp -R "$cs/VirconDefinitions" "$d/stage/VirconDefinitions"
( cd "$d/stage" && patch -s -p0 < "$here/patches/console-storage.patch" )
cp "$bios" "$d/bios.v32"
[ -n "$cart" ] && cp "$cart" "$d/cart.v32"
echo "installed in $d"
