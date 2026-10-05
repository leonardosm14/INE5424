#!/bin/bash
# Boots four vehicles, kills vehicle 1 (the PTP master) while they run, and checks
# that the lowest surviving vehicle takes over and the others follow it, with
# every survivor still finishing cleanly.
set -eu

cd "$(dirname "$0")/.."

IMAGE="${1:?usage: ./tests/run-handover.sh <initramfs> <logs-dir>}"
LOGS="${2:?usage: ./tests/run-handover.sh <initramfs> <logs-dir>}"

VM_COUNT=4
MCAST="${SO2_HANDOVER_MCAST:-239.5.4.25:15425}"
# After boot and calibration, well before the run ends, so the survivors still
# have time to notice the silence and elect nothing: the next MAC just answers.
KILL_AFTER="${SO2_KILL_AFTER:-8}"
TIMEOUT="${SO2_TIMEOUT:-120}"
PIDS=()

if ! command -v qemu-system-x86_64 >/dev/null; then
    echo "qemu-system-x86_64 is required (apt-get install qemu-system-x86)" >&2
    exit 1
fi

case "$LOGS" in
    /* | *..*)
        echo "the logs directory has to be a path inside the repository, and '$LOGS' is not" >&2
        exit 1
        ;;
esac

ACCEL="${SO2_ACCEL:-}"
CPU="${SO2_CPU:-}"
if [ -z "$ACCEL" ]; then
    ACCEL=tcg
    if printf 'quit\n' | timeout 20 qemu-system-x86_64 -machine q35,accel=kvm \
        -display none -monitor stdio -nodefaults >/dev/null 2>&1; then
        ACCEL=kvm
    fi
fi
if [ -z "$CPU" ]; then
    CPU=qemu64
    if [ "$ACCEL" = kvm ]; then
        CPU=host
    fi
fi

stop_fleet() {
    for pid in ${PIDS[@]+"${PIDS[@]}"}; do
        kill "$pid" 2>/dev/null || true
    done
}
trap stop_fleet EXIT

rm -rf "$LOGS"
mkdir -p "$LOGS"

for id in $(seq 1 "$VM_COUNT"); do
    timeout --signal=KILL "$TIMEOUT" \
        qemu-system-x86_64 \
        -machine q35 -m 128M -smp 1 -nographic \
        -accel "$ACCEL" -cpu "$CPU" \
        -kernel vm/x86_64-starter/bzImage -initrd "$IMAGE" \
        -append "console=ttyS0 loglevel=6 root=/dev/ram rdinit=/init so2.vm_id=$id" \
        -netdev socket,id=net0,mcast="$MCAST" \
        -device virtio-net-pci,netdev=net0,mac="$(printf '02:00:00:00:00:%02x' "$id")" \
        -serial "file:$LOGS/vm$id.log" -monitor none &
    PIDS+=($!)
done
echo "handover: $VM_COUNT vehicles running on $MCAST, vehicle 1 is killed after ${KILL_AFTER}s"

sleep "$KILL_AFTER"
kill "${PIDS[0]}" 2>/dev/null || true

# Only the survivors are waited for; the master is gone on purpose.
unfinished=0
for index in 1 2 3; do
    status=0
    wait "${PIDS[index]}" || status=$?
    if [ "$status" -ne 0 ]; then
        echo "handover: vm$((index + 1)) did not power off cleanly: status $status" >&2
        unfinished=$((unfinished + 1))
    fi
done
PIDS=()
trap - EXIT

if [ "$unfinished" -ne 0 ]; then
    exit 1
fi

# The same recovery the fleet test uses for a kernel message spliced into a line.
text() {
    tr -d '\r' <"$LOGS/vm$1.log" | sed -E 's/\[[[:space:]]*[0-9]+\.[0-9]+\].*$//'
}

failures=0

for id in 2 3 4; do
    if ! text "$id" | grep -q 'finished with status 0'; then
        echo "handover: vm$id did not finish cleanly after the master left" >&2
        failures=$((failures + 1))
    fi
done

# The survivor with the lowest MAC is the one that takes over, and only it.
takeovers=$(for id in 2 3 4; do text "$id" | grep -o 'PTP vm=[0-9]* took over as master'; done || true)
if [ "$takeovers" != "PTP vm=2 took over as master" ]; then
    echo "handover: expected vehicle 2 alone to take over, got: ${takeovers:-nobody}" >&2
    failures=$((failures + 1))
fi

# And the others keep synchronising, now to it.
for id in 3 4; do
    if ! text "$id" | grep -q 'PTP vm='"$id"' follows vm=2'; then
        echo "handover: vm$id never started following vehicle 2" >&2
        failures=$((failures + 1))
    fi
done

if [ "$failures" -ne 0 ]; then
    echo "handover: assertions failed" >&2
    exit 1
fi

echo "handover: vehicle 1 left, vehicle 2 took over as master and vehicles 3 and 4 follow it"
