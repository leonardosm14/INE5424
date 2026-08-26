#!/bin/bash
# Boots the fleet on an isolated multicast bus and waits for the vehicles to
# finish - each VM powers itself off when its components are done, so the test
# ends on an event and never on a clock. Only the QEMU processes started here
# are ever stopped, and every assertion is checked against the serial logs.
set -eu

cd "$(dirname "$0")/.."

IMAGE="${1:?usage: ./tests/run-fleet.sh <initramfs> <logs-dir>}"
LOGS="${2:?usage: ./tests/run-fleet.sh <initramfs> <logs-dir>}"

VM_COUNT="${SO2_VM_COUNT:-5}"
MCAST="${SO2_MCAST:-239.5.4.24:15424}"
# Fixed by the application: one process per entry of its assembly table.
COMPONENTS=5
TIMEOUT="${SO2_TIMEOUT:-180}"

EXPECTED=$((VM_COUNT * COMPONENTS))
PIDS=()

if ! command -v qemu-system-x86_64 >/dev/null; then
    echo "qemu-system-x86_64 is required to run the fleet (apt-get install qemu-system-x86)" >&2
    exit 1
fi

# The logs directory is wiped below, so it may not reach outside the repository.
# A directory inside it is still fair game and would go with it - pass the
# argument the Makefile passes.
case "$LOGS" in
    /* | *..*)
        echo "the logs directory has to be a path inside the repository, and '$LOGS' is not" >&2
        exit 1
        ;;
esac

# The application indexes what it heard by vehicle, and its table has room for
# MAX_VEHICLES. Past that it would stop recording in silence, and the failure
# would point at the library instead of at this knob.
if [ "$VM_COUNT" -gt 16 ]; then
    echo "SO2_VM_COUNT is $VM_COUNT, and the application records up to 16 vehicles" >&2
    exit 1
fi

# The other end of the same knob: the assertions below are about vehicles hearing
# each other, so a single one has nobody to hear and fails a test that is working
# as intended. Say so here instead of reporting it as a failed run.
if [ "$VM_COUNT" -lt 2 ]; then
    echo "SO2_VM_COUNT is $VM_COUNT, and the fleet test needs at least 2 vehicles" >&2
    exit 1
fi

# QEMU emulates unless it is told otherwise - its manual is explicit that "by
# default, tcg is used". Left at that, a machine that can virtualise would run
# x86 on x86 through the interpreter, and the latency measured would be the
# emulator's rather than this library's. The accelerator is printed next to the
# fleet, because a latency number without it means nothing.
# The CPU model goes with it. QEMU's default is qemu64, which advertises AMD
# nested virtualisation (svm); under emulation that costs nothing, but under KVM
# the host has no such thing to hand over and every VM says so on stderr. The
# guest runs no virtual machine of its own, so with KVM the honest model is the
# processor actually underneath.
# Both are overridable, because when a machine misbehaves the first thing worth
# knowing is whether it still misbehaves under plain emulation.
ACCEL="${SO2_ACCEL:-}"
CPU="${SO2_CPU:-}"
if [ -z "$ACCEL" ]; then
    # Asking what QEMU supports is not the same as asking whether it works here:
    # -accel help lists what the binary was built with, and /dev/kvm being
    # readable says nothing about virtualisation being available underneath. So
    # start KVM once and quit. Where all of that looks right and KVM still fails
    # to initialise - a VM inside a VM without nesting, a container handed the
    # device, WSL2 - the fleet would otherwise ask for -cpu host, which requires
    # KVM, and all five machines would die at once on the evaluator's computer.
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

# loglevel=6 keeps NOTICE and above, which still carries the kernel banner the
# check below matches, and drops the INFO chatter. That is not cosmetic: printk
# writes straight to the serial port while the application's own line is still
# being pushed through the tty, so an INFO message can land in the middle of a
# marker this script parses and fail the run. It is rare, and it happened; the
# parser below recovers from it as well, and this keeps it from arising.
for id in $(seq 1 "$VM_COUNT"); do
    timeout --signal=KILL "$TIMEOUT" \
        qemu-system-x86_64 \
        -machine q35 -m 128M -smp 1 -nographic \
        -accel "$ACCEL" -cpu "$CPU" \
        -kernel vm/x86_64-starter/bzImage -initrd "$IMAGE" \
        -append "console=ttyS0 loglevel=6 root=/dev/ram rdinit=/init so2.vm_id=$id" \
        -netdev socket,id=net0,mcast="$MCAST" \
        -device virtio-net-pci,netdev=net0,mac="$(printf '02:00:00:00:00:%02x' "$id")" \
        -object filter-dump,id=dump0,netdev=net0,file="$LOGS/vm$id.pcap" \
        -serial "file:$LOGS/vm$id.log" -monitor none &
    PIDS+=($!)
done
echo "fleet: $VM_COUNT vehicles running on $MCAST, accelerator $ACCEL, cpu $CPU"

unfinished=0
for index in "${!PIDS[@]}"; do
    status=0
    wait "${PIDS[index]}" || status=$?
    if [ "$status" -ne 0 ]; then
        echo "fleet: vm$((index + 1)) did not power off cleanly: status $status, limit ${TIMEOUT}s" >&2
        unfinished=$((unfinished + 1))
    fi
done
PIDS=()
trap - EXIT

if [ "$unfinished" -ne 0 ]; then
    exit 1
fi

# Checklist item 1: the kernel that booted is the supplied real-time one. The
# version is matched along with PREEMPT_RT, because booting another RT bzImage by
# accident is the failure the practical guide lists first.
realtime=$(grep -hEc '6\.15\.5.*PREEMPT_RT' "$LOGS"/vm*.log | grep -c '^[1-9]' || true)
if [ "$realtime" -ne "$VM_COUNT" ]; then
    echo "fleet: only $realtime of $VM_COUNT vehicles booted Linux 6.15.5 PREEMPT_RT" >&2
    exit 1
fi

ready=$(grep -ho 'READY vm=' "$LOGS"/vm*.log | wc -l)
if [ "$ready" -ne "$EXPECTED" ]; then
    echo "fleet: $ready components came up, and $EXPECTED were expected: $VM_COUNT vehicles of $COMPONENTS components each" >&2
    exit 1
fi

# A vehicle powers its machine off whichever way its components ended, so QEMU
# exits 0 either way. This is where the application's own status is read.
succeeded=$(grep -hoc 'finished with status 0' "$LOGS"/vm*.log | grep -c '^[1-9]' || true)
if [ "$succeeded" -ne "$VM_COUNT" ]; then
    echo "fleet: only $succeeded of $VM_COUNT vehicles reported every component finishing cleanly" >&2
    exit 1
fi

# What is left of a marker after a kernel message has been spliced into it: the
# message starts with its own timestamp and runs to the end of the line, so
# everything from there on belongs to it and not to the marker.
KERNEL_TAIL='s/\[[[:space:]]*[0-9]+\.[0-9]+\].*$//'

# Every component must have heard every other vehicle: one outgoing frame on the
# bus is not proof that the applications on the other side processed it. The
# interactive shell of /init shares the console, so a marker can come out with
# the prompt glued in front of it; match the marker, not the line.
if ! grep -ho 'RESULT vm=.*' "$LOGS"/vm*.log | tr -d '\r' | sed -E "$KERNEL_TAIL" |
    awk -v vehicles="$VM_COUNT" -v components="$COMPONENTS" '
        {
            delete value
            for (i = 1; i <= NF; i++) {
                split($i, pair, "=")
                value[pair[1]] = pair[2]
            }
            # Every remote component has to have been heard. This is the exact
            # assertion, and it subsumes the list of peer vehicles the component
            # also reports.
            if (value["sources"] != (vehicles - 1) * components) {
                printf "vm%s %s: heard %s of the %d remote components\n",
                    value["vm"], value["role"], value["sources"],
                    (vehicles - 1) * components > "/dev/stderr"
                failures++
            }
            # And most of its readings taken. The floor is generous on purpose:
            # the vehicles do not boot at the same instant, and one that starts
            # early stops listening before one that started late has finished
            # publishing. What this catches is a component that barely hears a
            # peer, which is a real fault; the exact count is not a property of
            # the library.
            if (value["scarcest"] < value["sent"] / 2) {
                printf "vm%s %s: took only %s readings from some component, of %s\n",
                    value["vm"], value["role"], value["scarcest"],
                    value["sent"] > "/dev/stderr"
                failures++
            }
            # And nothing lost in the middle. This is the strict half of the
            # check: a vehicle that booted late shifts the first sequence number
            # it hears, but it never leaves a hole between two it did hear.
            if (value["gaps"] != 0) {
                printf "vm%s %s: %s readings missing between ones that did arrive\n",
                    value["vm"], value["role"], value["gaps"] > "/dev/stderr"
                failures++
            }
            reported++
        }
        END {
            if (reported != vehicles * components) {
                printf "only %d of %d components reported\n",
                    reported, vehicles * components > "/dev/stderr"
                failures++
            }
            exit failures > 0 ? 1 : 0
        }'; then
    echo "fleet: assertions failed" >&2
    exit 1
fi

# The vehicles are agents too, and they reach each other through the same
# end-point their components use - which is what one API for every agent means,
# shown rather than claimed. Each one has to have heard the other four.
if ! grep -ho 'VEHICLE vm=.*' "$LOGS"/vm*.log | tr -d '\r' | sed -E "$KERNEL_TAIL" |
    awk -v vehicles="$VM_COUNT" '
        {
            delete value
            for (i = 1; i <= NF; i++) {
                split($i, pair, "=")
                value[pair[1]] = pair[2]
            }
            if (value["peers"] != vehicles - 1) {
                printf "vm%s: the vehicle itself heard %s of the %d other vehicles\n",
                    value["vm"], value["peers"], vehicles - 1 > "/dev/stderr"
                failures++
            }
            reported++
        }
        END {
            if (reported != vehicles) {
                printf "only %d of %d vehicles reported as an agent of their own\n",
                    reported, vehicles > "/dev/stderr"
                failures++
            }
            exit failures > 0 ? 1 : 0
        }'; then
    echo "fleet: the vehicles did not all reach one another" >&2
    exit 1
fi

echo "fleet: $EXPECTED components each took the readings of all $(((VM_COUNT - 1) * COMPONENTS)) remote components, with no sequence gaps"
echo "fleet: and each of the $VM_COUNT vehicles reached the other $((VM_COUNT - 1)) on the same API"
