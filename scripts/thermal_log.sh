#!/usr/bin/env bash
# Log thermal zones on the connected device once a second, without root.
#
#   ./scripts/thermal_log.sh start            # begins logging on the device
#   ./scripts/thermal_log.sh stop <out.txt>   # stops, pulls the log, prints a summary
#
# Zones: every gpuss-*, cpu-*, ddr and battery zone the shell can read.
# Each line: <unix time> <zone>=<millidegrees> ...
# Use it where KGSL clock/load sysfs is not readable; GPU temperature then
# stands in for the thermal state of a run.
set -euo pipefail
ADB="${ADB:-adb}"
DIR=/data/local/tmp
cmd="${1:?usage: thermal_log.sh start | stop <out.txt>}"

case "$cmd" in
start)
    "$ADB" shell "cat > $DIR/thermal_log.sh" <<'DEV'
rm -f /data/local/tmp/thermal_stop /data/local/tmp/thermal.csv
Z=""
for z in /sys/class/thermal/thermal_zone*; do
  case $(cat $z/type 2>/dev/null) in gpuss-*|cpu-*|ddr|battery) Z="$Z $z";; esac
done
while [ ! -f /data/local/tmp/thermal_stop ]; do
  line=$(date +%s)
  for z in $Z; do line="$line $(cat $z/type)=$(cat $z/temp)"; done
  echo "$line" >> /data/local/tmp/thermal.csv
  sleep 1
done
DEV
    "$ADB" shell "nohup sh $DIR/thermal_log.sh >/dev/null 2>&1 &"
    echo "thermal log started"
    ;;
stop)
    out="${2:?usage: thermal_log.sh stop <out.txt>}"
    "$ADB" shell "touch $DIR/thermal_stop"
    sleep 2
    "$ADB" pull "$DIR/thermal.csv" "$out" >/dev/null
    awk '{ for (i = 2; i <= NF; i++) { split($i, kv, "="); t = kv[2] / 1000;
             g = kv[1] ~ /^gpuss/ ? "gpu" : kv[1] ~ /^cpu/ ? "cpu" : kv[1];
             if (t > m[NR, g]) m[NR, g] = t; seen[g] = 1 }
           n = NR }
         END { for (g in seen) { s = 0; mx = 0
                 for (r = 1; r <= n; r++) { s += m[r, g]; if (m[r, g] > mx) mx = m[r, g] }
                 printf "%-8s start %.1f  avg %.1f  max %.1f C\n", g, m[1, g], s / n, mx } }' "$out"
    echo "$(wc -l < "$out") samples in $out"
    ;;
*) echo "usage: thermal_log.sh start | stop <out.txt>" >&2; exit 2 ;;
esac
