#!/usr/bin/env bash
# Build the swapchain storage test APK.
#   bash tools/swaptest/build.sh <libvulkan_freedreno.so> [out.apk]
set -euo pipefail
HERE="$(cd "$(dirname "$0")/../.." && pwd)"
DRV="$1"; OUT="${2:-$HERE/build/swaptest/swaptest.apk}"
NDK="$HERE/src/android-ndk-r28c"
BIN="$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin"
SDK="$(cygpath "$LOCALAPPDATA")/Android/Sdk"
BT="$SDK/build-tools/36.0.0"
JAR="$(ls -d "$SDK"/platforms/android-*/android.jar | head -1)"
JBR="/c/Program Files/Android/Android Studio/jbr/bin"
MESA="$HERE/src/mesa-26.3.1-magic"
W="$HERE/build/swaptest"; mkdir -p "$W/lib/arm64-v8a"
S="$HERE/tools/swaptest"

glslang -V --target-env vulkan1.1 --vn swap_comp_spv -o "$(cygpath -w "$W/swap_comp_spv.h")" "$(cygpath -w "$S/swap.comp")" >/dev/null
CC="$BIN/clang.exe --target=aarch64-linux-android30"
m() { cygpath -m "$1"; }
$CC -O2 -fPIC -shared -Wall -Wno-unused-variable -I "$(m "$W")" -I "$(m "$HERE/tools/probe")" \
    -I "$(m "$MESA/include")" -I "$(m "$MESA/include/android_stub")" \
    -o "$(m "$W/lib/arm64-v8a/libswaptest.so")" "$(m "$S/main.c")" -landroid -llog -ldl
$CC -O2 -fPIC -shared -Wl,-soname,libhardware.so -o "$(m "$W/lib/arm64-v8a/libhardware.so")" "$(m "$S/hwstub.c")"
cp "$DRV" "$W/lib/arm64-v8a/libtu_test.so"

"$BT/aapt2.exe" link -o "$(cygpath -w "$W/base.apk")" -I "$(cygpath -w "$JAR")" \
    --manifest "$(cygpath -w "$S/AndroidManifest.xml")"
python - "$(cygpath -m "$W")" <<'PY'
import sys, zipfile, os
w = sys.argv[1]
with zipfile.ZipFile(os.path.join(w, 'base.apk'), 'a') as z:
    for f in os.listdir(os.path.join(w, 'lib/arm64-v8a')):
        z.write(os.path.join(w, 'lib/arm64-v8a', f), 'lib/arm64-v8a/' + f, compress_type=zipfile.ZIP_STORED)
PY
"$BT/zipalign.exe" -f -p 4 "$(cygpath -w "$W/base.apk")" "$(cygpath -w "$W/aligned.apk")"
KS="$W/debug.keystore"
[ -f "$KS" ] || "$JBR/keytool.exe" -genkeypair -keystore "$(cygpath -w "$KS")" -storepass android \
    -keypass android -alias debug -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=swaptest" >/dev/null 2>&1
PATH="$JBR:$PATH" "$BT/apksigner.bat" sign --ks "$(cygpath -w "$KS")" --ks-pass pass:android \
    --out "$(cygpath -w "$OUT")" "$(cygpath -w "$W/aligned.apk")"
echo "built $OUT"
