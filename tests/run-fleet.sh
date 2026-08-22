#!/bin/bash
# Boots <vm-count> vehicles in the background on the shared multicast
# segment, staggering starts so kernels don't all boot at once and fight
# for host CPU.
set -euo pipefail

cd "$(dirname "$0")/.."

VM_COUNT="${1:?usage: ./tests/run-fleet.sh <vm-count>}"
BOOT_STAGGER_SECONDS="${SO2_BOOT_STAGGER:-2}"

for i in $(seq 1 "$VM_COUNT"); do
    ./tests/run-one-vm.sh "$i"
    sleep "$BOOT_STAGGER_SECONDS"
done

echo "$VM_COUNT vehicles booting in background, logs in logs/"

