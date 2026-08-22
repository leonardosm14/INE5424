#!/bin/bash
# Boots the vehicle fleet, lets it exchange ping/pong for a fixed window,
# stops it, then aggregates each component's RTT statistics into one overall
# fleet-wide average latency report in microseconds.
set -euo pipefail

cd "$(dirname "$0")/.."

VM_COUNT="${1:-5}"
TEST_SECONDS="${2:-20}"

./tests/run-fleet.sh "$VM_COUNT"
sleep "$TEST_SECONDS"
./tests/stop-fleet.sh

fields="$(grep -HoE '\[[a-z]+\] RTT stats: avg [0-9.]+ [µu]s \| min [0-9.]+ [µu]s \| max [0-9.]+ [µu]s \| [0-9]+ samples' logs/vm*.log \
    | sed -E 's/^([^:]+):\[([a-z]+)\] RTT stats: avg ([0-9.]+) [µu]s \| min ([0-9.]+) [µu]s \| max ([0-9.]+) [µu]s \| ([0-9]+) samples$/\1 \2 \3 \4 \5 \6/' \
    || true)"

if [[ -z "$fields" ]]; then
    echo "No RTT statistics captured (VMs may not have finished booting in ${TEST_SECONDS}s)." >&2
    exit 1
fi

echo "$fields" | awk '
    {
        key = $1 SUBSEP $2
        avg[key] = $3; mn[key] = $4; mx[key] = $5; n[key] = $6
    }
    END {
        total_n = 0; weighted_sum = 0; gmin = -1; gmax = -1
        for (key in avg) {
            weighted_sum += avg[key] * n[key]
            total_n += n[key]
            if (gmin < 0 || mn[key] < gmin) gmin = mn[key]
            if (mx[key] > gmax) gmax = mx[key]
        }
        printf "Average RTT: %.1f µs (min %.1f µs, max %.1f µs, %d samples)\n", weighted_sum/total_n, gmin, gmax, total_n
    }
'
