#!/usr/bin/env bash
# Run swaptest once per swapchain format on the connected device and report
# the pixel check and how the display composed the frame.
#   bash tools/swaptest/run_formats.sh [outdir]
set -u
OUT="${1:-results/swaptest}"; mkdir -p "$OUT"
PKG=dev.turnipa22.swaptest
names=(RGBA8 BGRA8 A2B10G10R10 RGBA16F RGB565)
for i in 0 1 2 3 4; do
    n=${names[$i]}
    adb shell "setprop debug.swaptest.format $i; am force-stop $PKG; input keyevent KEYCODE_WAKEUP"
    adb logcat -c
    adb shell "am start -n $PKG/android.app.NativeActivity" >/dev/null
    sleep 7
    adb logcat -d | grep -E " swaptest" > "$OUT/$n-log.txt"
    adb shell dumpsys SurfaceFlinger > "$OUT/$n-sf.txt"
    layer=$(sed -n '/^HWC3 display_id: 0/,/^------------SDM/p' "$OUT/$n-sf.txt" | grep -m1 "NativeActivity" |
            sed -E 's/.*composition: *([A-Z_]+\/[A-Z_]+).*format: *([A-Za-z0-9_]+).*/\1 \2/')
    rot=$(sed -n '/^HWC3 display_id: 0/,/Color Sampling/p' "$OUT/$n-sf.txt" | grep -c "Rot-inl")
    echo "$n | $(grep -o 'storage [A-Za-z]*' "$OUT/$n-log.txt" | head -1) | $(grep -o 'ubwc_bit=[01]' "$OUT/$n-log.txt" | head -1) |" \
         "$(grep -o '[0-9]* bad pixels' "$OUT/$n-log.txt" | head -1) | $layer | inline-rotator=$rot"
done
adb shell "am force-stop $PKG; setprop debug.swaptest.format ''"
