#!/bin/sh
# usage: run_tests.sh [bindir]     (POSIX sh, cmp, od, tr; builds nothing)
#   bindir holds v32pi, raster_test, raster_diff_test, storage_test, band_test and input_test (default ../bin)
#   V32_CART=file.v32  also runs the cartridge smoke test with that game
cd "$(dirname "$0")" || exit 1
B=${1:-../bin}
case $B in /*) ;; *) B=$OLDPWD/$B ;; esac
T=${TMPDIR:-/tmp}/v32pi_test.$$; mkdir -p "$T"; trap 'rm -rf "$T"' EXIT
pass=0; fail=0
ok()  { pass=$((pass+1)); }
bad() { fail=$((fail+1)); echo "FAIL: $1"; }

# unit tests (no BIOS, no cartridge)
for t in raster_test raster_diff_test storage_test band_test input_test; do
  if "$B/$t" > "$T/$t.out" 2>&1; then ok; tail -1 "$T/$t.out"; else bad "$t"; cat "$T/$t.out"; fi
done

# the embedded BIOS boots: golden frame and audio hashes (fixed clock, so they never depend on the date)
"$B/v32pi" --fixed-clock --hash --frames 240 --dump 30,120,239 --out "$T" > "$T/boot.txt" 2>"$T/boot.err" || bad "boot run: $(cat "$T/boot.err")"
"$B/v32pi" --fixed-clock --hash --bands 3 --frames 240 --dump 30,120,239 --out "$T" > "$T/boot3.txt" 2>/dev/null
if cmp -s "$T/boot3.txt" golden/boot.hash; then ok; else bad "BIOS boot in 3 bands differs from the golden hashes"; fi
if cmp -s "$T/boot.txt" golden/boot.hash; then ok; else bad "BIOS boot output differs from golden/boot.hash"; diff golden/boot.hash "$T/boot.txt" | head -6; fi

# determinism: the same run twice gives the same bytes
"$B/v32pi" --fixed-clock --hash --frames 240 --dump 30,120,239 --out "$T" > "$T/boot2.txt" 2>/dev/null
cmp -s "$T/boot.txt" "$T/boot2.txt" && ok || bad "two identical runs differ"

# a card image: a new file is created and formatted, a second run reloads it, a damaged one is refused
rm -f "$T/card.img"
"$B/v32pi" --fixed-clock --frames 5 --card "$T/card.img" --out "$T" 2>/dev/null || bad "card: first run"
size=$(wc -c < "$T/card.img" | tr -d ' ')
[ "$size" = 1048584 ] && ok || bad "card size $size, expected 1048584"
[ "$(head -c 8 "$T/card.img")" = "V32-MEMC" ] && ok || bad "card signature"
"$B/v32pi" --fixed-clock --frames 5 --card "$T/card.img" --out "$T" 2>/dev/null && ok || bad "card: reload"
printf 'JUNKJUNK' | dd of="$T/card.img" bs=1 conv=notrunc 2>/dev/null
if "$B/v32pi" --fixed-clock --frames 5 --card "$T/card.img" --out "$T" 2>/dev/null; then bad "card: damaged signature accepted"; else ok; fi

# optional: a real cartridge (not shipped); the console must neither halt nor stay blank
if [ -n "$V32_CART" ]; then
  if "$B/v32pi" --fixed-clock --frames 600 --cart "$V32_CART" --press start@300+5 -v --out "$T" 2>"$T/cart.err"; then
    if grep -q HALTED "$T/cart.err"; then bad "cartridge halted"; else ok; fi
  else bad "cartridge run: $(tail -1 "$T/cart.err")"; fi
fi

echo "tests: $pass passed, $fail failed"
[ "$fail" = 0 ]
