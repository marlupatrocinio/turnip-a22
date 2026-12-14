#!/usr/bin/env bash
# A/B the A22 "magic" register values (Turnip's table vs the stock driver's)
# with the probe benchmarks, using a driver built with
# patches/diag/0101-tu-magic-register-override.patch.
#
#   ./scripts/magic_ab.sh <turnip-a22-magic-*.adpkg.zip> [rounds]
#
# Steps: push the driver and probe tools, verify with liba22cap.so that the
# override reaches the command stream, run alternating rounds of a22passes
# and a22bench for each configuration, then the a22ubwc readback test.
# Results go to results/magic/<timestamp>/. Keep the screen on.
set -euo pipefail

ZIP="${1:?usage: magic_ab.sh <adpkg.zip> [rounds]}"
ROUNDS="${2:-4}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TOOLS="$HERE/build/probe-tools"
OUT="$HERE/results/magic/$(date +%Y%m%d-%H%M%S)"
D=/data/local/tmp/magic
mkdir -p "$OUT"

case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) export MSYS_NO_PATHCONV=1
    localpath() { cygpath -w "$1"; } ;; *) localpath() { printf '%s' "$1"; } ;; esac

# name|TU_MAGIC_OVERRIDE value
CONFIGS=(
    "base|"
    "uche|e11=80,e12=40000000"
    "stock|e11=80,e12=40000000,ae03=10000402,b602=40700"
)

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
unzip -q -o "$ZIP" -d "$TMP"
adb shell mkdir -p "$D"
adb push "$(localpath "$TMP/libvulkan_freedreno.so")" "$D/" >/dev/null
for t in a22passes a22bench a22ubwc liba22cap.so; do
    adb push "$(localpath "$TOOLS/$t")" "$D/" >/dev/null
done
adb shell "chmod 755 $D/a22passes $D/a22bench $D/a22ubwc"
adb shell getprop ro.product.model | tee "$OUT/device.txt"

echo "== verify override reaches the GPU"
adb shell "cd $D && TU_MAGIC_OVERRIDE=e11=80,e12=40000000,ae03=10000402,b602=40700 \
    CAP_OUT=$D/cap.txt LD_PRELOAD=$D/liba22cap.so PASS_SIZES=80x45 PASS_N=2 PASS_REPS=1 \
    ./a22passes ./libvulkan_freedreno.so >/dev/null 2>&1; \
    grep -E '^(00e11|00e12|0ae03|0b602) ' cap.txt" | tee "$OUT/verify.txt"

echo "== A/B rounds: $ROUNDS"
for r in $(seq 1 "$ROUNDS"); do
    for c in "${CONFIGS[@]}"; do
        name="${c%%|*}"; val="${c#*|}"
        echo "-- round $r $name"
        adb shell "cd $D && TU_MAGIC_OVERRIDE='$val' PASS_SIZES=320x180,1280x720 PASS_N=200 PASS_REPS=20 \
            ./a22passes ./libvulkan_freedreno.so 2>&1" \
            | sed -n "s/^PASSES /$name r$r /p" | tee -a "$OUT/passes.txt"
        adb shell "cd $D && TU_MAGIC_OVERRIDE='$val' BENCH_FRAMES=240 ./a22bench ./libvulkan_freedreno.so 2>&1" \
            | sed -n "s/^BENCH /$name r$r /p" | tee -a "$OUT/bench.txt"
    done
done

echo "== UBWC readback"
for c in "${CONFIGS[@]}"; do
    name="${c%%|*}"; val="${c#*|}"
    adb shell "cd $D && TU_MAGIC_OVERRIDE='$val' ./a22ubwc ./libvulkan_freedreno.so 2>&1" \
        | sed "s/^/$name /" | tee -a "$OUT/ubwc.txt"
done
adb shell "cd $D && TU_DEBUG=noubwc ./a22ubwc ./libvulkan_freedreno.so 2>&1" \
    | sed "s/^/noubwc /" | tee -a "$OUT/ubwc.txt"
adb shell "cd $D && ./a22ubwc /vendor/lib64/hw/vulkan.adreno.so 2>&1" \
    | sed "s/^/stockdrv /" | tee -a "$OUT/ubwc.txt"

python "$(localpath "$HERE/scripts/magic_ab_summary.py")" "$(localpath "$OUT")" | tee "$OUT/summary.txt"
echo "results in $OUT"
