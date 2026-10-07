#!/bin/bash
# Boots one VM on an image whose program is the clock test, and reads its
# verdict off the console. The driver only exists inside the VM's kernel, so
# this is the only place it can be tested. The VM powers itself off once the
# test is done, so this waits on an event and never on a timer.
set -eu

cd "$(dirname "$0")/.."

IMAGE="${1:?usage: ./tests/run-clock.sh <initramfs>}"
LOG="$(dirname "$IMAGE")/clock.log"
TIMEOUT="${SO2_TIMEOUT:-120}"

timeout --signal=KILL "$TIMEOUT" \
    qemu-system-x86_64 \
    -machine q35 -m 128M -smp 1 -nographic \
    -kernel vm/x86_64-starter/bzImage -initrd "$IMAGE" \
    -append "console=ttyS0 loglevel=6 root=/dev/ram rdinit=/init so2.vm_id=1" \
    -nic none -serial "file:$LOG" -monitor none

if ! grep -q 'CLOCK monotonic=1 forward=1 shared=1' "$LOG"; then
    echo "clock: the driver failed inside the VM:" >&2
    grep -a 'CLOCK' "$LOG" >&2 || echo "  the test never reported; see $LOG" >&2
    exit 1
fi
echo "clock: inside a VM, the driver never steps back nor repeats after a backward correction, shows a forward one at once, and one process sees another's correction"
