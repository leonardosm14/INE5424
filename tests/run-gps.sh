#!/bin/bash
# Boots two VMs running the GPS test: a free vehicle, which must move, stay on
# the grid and accelerate, and one pinned to quadrant 3, which must stay at its
# centre.
set -eu

cd "$(dirname "$0")/.."

IMAGE="${1:?usage: ./tests/run-gps.sh <initramfs>}"
DIR="$(dirname "$IMAGE")"
TIMEOUT="${SO2_TIMEOUT:-120}"

boot() {
    timeout --signal=KILL "$TIMEOUT" \
        qemu-system-x86_64 \
        -machine q35 -m 128M -smp 1 -nographic \
        -kernel vm/x86_64-starter/bzImage -initrd "$IMAGE" \
        -append "console=ttyS0 loglevel=6 root=/dev/ram rdinit=/init so2.vm_id=1 $2" \
        -nic none -serial "file:$DIR/$1.log" -monitor none
}

boot gps-vehicle ""
boot gps-rsu "so2.quadrant=3"

if ! grep -aq 'GPS x=[0-9]* y=[0-9]* quadrant=[1-4] on_grid=1 constant=0 moved=1 smooth=1 accelerating=1' \
        "$DIR/gps-vehicle.log"; then
    echo "gps: a vehicle did not accelerate smoothly across the grid:" >&2
    grep -a 'GPS' "$DIR/gps-vehicle.log" >&2 || echo "  the test never reported; see $DIR/gps-vehicle.log" >&2
    exit 1
fi
if ! grep -aq 'GPS placed=1' "$DIR/gps-vehicle.log"; then
    echo "gps: the driver did not put a vehicle where it was told to, clamped to the grid:" >&2
    grep -a 'GPS' "$DIR/gps-vehicle.log" >&2 || true
    exit 1
fi
# The centre of quadrant 3, the one told on the command line.
if ! grep -aq 'GPS x=750 y=750 quadrant=3 on_grid=1 constant=1 moved=0 smooth=1 accelerating=0' \
        "$DIR/gps-rsu.log"; then
    echo "gps: a machine told to stay in quadrant 3 did not stay at its centre, 750 750:" >&2
    grep -a 'GPS' "$DIR/gps-rsu.log" >&2 || echo "  the test never reported; see $DIR/gps-rsu.log" >&2
    exit 1
fi
echo "gps: inside a VM, the driver puts a vehicle where it is told, and otherwise answers where it is, which accelerates from rest and never moves faster than it can, and keeps a machine told its quadrant at the centre of it"
