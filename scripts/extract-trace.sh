#!/bin/bash
# Cuts the same stretch out of every vehicle of the Artery dataset.
#   ./scripts/extract-trace.sh <DatasetReader dir> [start_s [seconds]]
set -euo pipefail

SOURCE="${1:?usage: ./scripts/extract-trace.sh <DatasetReader dir> [start_s [seconds]]}"
START="${2:-1750}"
SECONDS_LONG="${3:-30}"

cd "$(dirname "$0")/.."
mkdir -p app/dataset

for n in $(seq 0 14); do
    in="$SOURCE/dataset/dynamics-vehicle_$n.csv"
    [ -f "$in" ] || { echo "extract-trace: $in not found" >&2; exit 1; }
    # Seconds are counted from the vehicle's own first row.
    awk -F, -v start="$START" -v len="$SECONDS_LONG" '
        NR == 1 { print; next }
        NR == 2 { t0 = $1 }
        { s = ($1 - t0) / 1000000 }
        s >= start && s < start + len { print }
    ' "$in" > "app/dataset/vehicle_$n.csv"
    echo "app/dataset/vehicle_$n.csv: $(($(wc -l < "app/dataset/vehicle_$n.csv") - 1)) rows"
done
