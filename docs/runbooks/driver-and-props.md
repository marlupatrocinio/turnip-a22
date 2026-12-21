# Driver and switch setup

How to put a driver package on a device and control its switches. Ask the owner before each step that changes the device.

## Inputs
- A package: `dist/*.adpkg.zip` (release) or `dist-*/*.adpkg.zip` (test builds, see [../../patches/CONTEXT.md](../../patches/CONTEXT.md))
- `adb` on the PC, device connected and authorised

## Install a package
1. Push it: `adb push <pkg>.adpkg.zip /sdcard/Download/`
2. The owner imports it in the front-end (GameNative / Winlator container settings, Eden driver manager) and selects it for the game. Driver import is a UI step; it is not scripted.
3. Check which driver loaded: the front-end's overlay or `adb logcat -d | grep -i "turnip\|freedreno"` after the game starts. The device name the driver reports is `Turnip Adreno (TM) 22`.

## Switches (`debug.mesa.*` props)
Mesa reads Android props as the lowercase environment name with `_` -> `.` and a `debug.mesa.` prefix: `TU_DEBUG` -> `debug.mesa.tu.debug`.

| Do | Command |
|---|---|
| set | `adb shell setprop debug.mesa.<name> <value>` |
| read | `adb shell getprop debug.mesa.<name>` |
| clear | `adb shell setprop debug.mesa.<name> ''` |
| list all set | `adb shell getprop \| grep debug.mesa` |

- Props are read when the driver loads: force-stop the app after a change (`adb shell am force-stop <package>`).
- Props do not survive a reboot.
- Switches each package understands are listed in its patch (`patches/`, `patches/experimental/`, `patches/diag/`). The released one: `debug.mesa.tu.ubwc.gpu.only` (default on).

## Before handing the device back
Clear every switch you set and say which package each game is left on.

## Check
`getprop | grep debug.mesa` shows only what the owner expects, and the log line in step 3 names our driver.
