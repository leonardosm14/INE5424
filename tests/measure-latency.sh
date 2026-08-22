#!/bin/bash
# Boots the vehicle fleet, lets it exchange ping/pong for a fixed window,
# stops it, then aggregates each component's own running latency summary
# (see app/vehicle.cpp's Rtt_Stats, "[role] latency: avg ... " lines)
# into one overall average-latency report.
set -euo pipefail

cd "$(dirname "$0")/.."

VM_COUNT="${1:-5}"
TEST_SECONDS="${2:-20}"

./tests/run-fleet.sh "$VM_COUNT"
sleep "$TEST_SECONDS"
./tests/stop-fleet.sh

# Each component prints its own updated summary every few seconds, so only
# the last line per (log file, role) reflects its full-run stats; awk keeps
# whichever it sees last for a given key, since grep preserves log order.
# No end-of-line anchor on the extraction pattern: lines go through the
# guest's ttyS0, which applies ONLCR (\n -> \r\n), and grep -o only needs to
# match the substring, so the trailing \r (or lack thereof) is irrelevant.
fields="$(grep -HoE '\[[a-z]+\] latency: avg [0-9.]+ ms \| min [0-9.]+ ms \| max [0-9.]+ ms \| [0-9]+ samples' logs/vm*.log \
    | sed -E 's/^([^:]+):\[([a-z]+)\] latency: avg ([0-9.]+) ms \| min ([0-9.]+) ms \| max ([0-9.]+) ms \| ([0-9]+) samples$/\1 \2 \3 \4 \5 \6/' \
    || true)"

if [[ -z "$fields" ]]; then
    echo "No latency summaries captured (VMs may not have finished booting in ${TEST_SECONDS}s)." >&2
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
        printf "Average latency: %.3f ms (min %.3f ms, max %.3f ms, %d samples)\n", weighted_sum/total_n, gmin, gmax, total_n
    }
'

