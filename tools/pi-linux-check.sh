#!/bin/sh
# Measure v32pi on a Raspberry Pi running Linux (64-bit OS recommended): tests, rasterizer bench, and a real game.
#   CS=/path/to/ComputerSoftware CART=/path/to/game.v32 sh tools/pi-linux-check.sh > pi-report.txt
# Needs g++, make, zip is not needed.  Takes a few minutes.  Paste pi-report.txt back.
set -u
cd "$(dirname "$0")/.." || exit 1
: "${CS:?set CS=/path/to/ComputerSoftware}"
echo "== machine"; uname -a; grep -m1 -i "model name\|Model" /proc/cpuinfo; nproc
cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2>/dev/null
vcgencmd measure_clock arm 2>/dev/null; vcgencmd get_throttled 2>/dev/null
g++ --version | head -1
for opt in "-O2" "-O3"; do
  echo; echo "== build and bench with CXXFLAGS=$opt"
  rm -rf build bin
  make -j4 CS="$CS" CXXFLAGS="$opt" bin/bench bin/v32pi >/dev/null 2>&1 || { echo "build failed"; make CS="$CS" CXXFLAGS="$opt" bin/bench 2>&1 | tail -5; continue; }
  ./bin/bench
  if [ -n "${CART:-}" ]; then
    for b in 1 2 4; do
      echo "-- game, 600 frames, start pressed at 300, --bands $b"
      ./bin/v32pi --cart "$CART" --fixed-clock --press start@300+3 --bands $b --frames 600 --out /tmp 2>&1 | tail -1
    done
  fi
done
echo; echo "== tests (-O2)"
rm -rf build bin; make CS="$CS" test 2>&1 | grep -E "checks|agree|tests:|FAIL|error"
