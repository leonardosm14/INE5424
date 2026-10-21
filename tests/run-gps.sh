#!/bin/bash
# Boots two VMs on an image whose program is the GPS test, and reads their
# verdicts off the console. One boots as a vehicle, free to drive, and has to
# answer a quadrant from 1 to 4. The other is told its quadrant on the kernel
# command line, as an RSU is, and has to stay in it. Each VM powers itself off
# once the test is done, so this waits on an event and never on a timer.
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

if ! grep -aq 'GPS quadrant=[1-4] in_range=1' "$DIR/gps-vehicle.log"; then
    echo "gps: a vehicle did not get a quadrant from 1 to 4:" >&2
    grep -a 'GPS' "$DIR/gps-vehicle.log" >&2 || echo "  the test never reported; see $DIR/gps-vehicle.log" >&2
    exit 1
fi
if ! grep -aq 'GPS quadrant=3 in_range=1 constant=1' "$DIR/gps-rsu.log"; then
    echo "gps: a machine told to stay in quadrant 3 did not:" >&2
    grep -a 'GPS' "$DIR/gps-rsu.log" >&2 || echo "  the test never reported; see $DIR/gps-rsu.log" >&2
    exit 1
fi
echo "gps: inside a VM, the driver places a vehicle in a quadrant from 1 to 4, and keeps a machine told its quadrant where it was put"
