#!/bin/bash
# Boots the fleet on a private multicast bus, plus the four RSUs, one fixed in
# each quadrant, every vehicle in a quadrant takes its time from. The vehicles
# are put in quadrants at boot, so the run is reproducible: what each of them
# has to hear follows from who shares its quadrant. It waits for the vehicles to
# finish. Each vehicle powers itself
# off once its components are done, so the test ends on an event and never on a
# timer; the RSUs have nothing to finish and are stopped once the vehicles are
# all done. Only the QEMU processes started here are ever stopped, and every
# assertion is checked against the serial logs.
set -eu

cd "$(dirname "$0")/.."

IMAGE="${1:?usage: ./tests/run-fleet.sh <initramfs> <logs-dir>}"
LOGS="${2:?usage: ./tests/run-fleet.sh <initramfs> <logs-dir>}"

VM_COUNT="${SO2_VM_COUNT:-6}"
MCAST="${SO2_MCAST:-239.5.4.24:15424}"
# The quadrant of vehicle 1, 2, 3... Two vehicles share the first, one is alone
# in the second, two share the third, one is alone in the fourth.
QUADRANTS=(${SO2_QUADRANTS:-1 1 2 3 3 4 1 2 3 4 1 2 3 4 1 2})
# Fixed by the application: one process per entry of its assembly table.
COMPONENTS=5
TIMEOUT="${SO2_TIMEOUT:-180}"

# The ids of the RSUs, the same constants the application holds: the RSU of
# quadrant 1 is 250, and so on.
RSU_FIRST_ID=250
RSU_COUNT=4
CENTRAL_ID=254

EXPECTED=$((VM_COUNT * COMPONENTS))
PIDS=()
RSU_PIDS=()

if ! command -v qemu-system-x86_64 >/dev/null; then
    echo "qemu-system-x86_64 is required to run the fleet (apt-get install qemu-system-x86)" >&2
    exit 1
fi

# The logs directory gets wiped below, so it must not point outside the
# repository. Anything under it is fine. Pass what the Makefile passes.
case "$LOGS" in
    /* | *..*)
        echo "the logs directory has to be a path inside the repository, and '$LOGS' is not" >&2
        exit 1
        ;;
esac

# The application indexes what it heard by vehicle, in a table sized for
# MAX_VEHICLES, and drops a reading whose vehicle falls outside it without
# saying anything. Catching that here means the failure names this knob instead
# of looking like a library bug. Note that vehicle ids start at 1 while the
# table is indexed from 0, so id MAX_VEHICLES is the first one that does not
# fit.
if [ "$VM_COUNT" -gt 16 ]; then
    echo "SO2_VM_COUNT is $VM_COUNT, and the application records up to 16 vehicles" >&2
    exit 1
fi

# The other end of the same knob. The assertions below are about vehicles
# hearing each other, so a lone vehicle fails a test that is working fine. Say so
# here rather than reporting a failed run.
if [ "$VM_COUNT" -lt 2 ]; then
    echo "SO2_VM_COUNT is $VM_COUNT, and the fleet test needs at least 2 vehicles" >&2
    exit 1
fi

# Every vehicle needs a quadrant, and there are four of them.
if [ "${#QUADRANTS[@]}" -lt "$VM_COUNT" ]; then
    echo "SO2_QUADRANTS names ${#QUADRANTS[@]} quadrants, and there are $VM_COUNT vehicles" >&2
    exit 1
fi
QUADRANTS=("${QUADRANTS[@]:0:$VM_COUNT}")
for quadrant in "${QUADRANTS[@]}"; do
    case "$quadrant" in
        1 | 2 | 3 | 4) ;;
        *)
            echo "SO2_QUADRANTS holds '$quadrant', and the quadrants are 1 to 4" >&2
            exit 1
            ;;
    esac
done

# QEMU emulates unless told otherwise, so a machine that could virtualise would
# still run x86 through the interpreter and we would be timing the emulator. The
# accelerator is printed with the fleet because it moves the numbers by an order
# of magnitude. The CPU model follows it: qemu64 advertises nested
# virtualisation, which the host cannot hand over under KVM, and every VM
# complains about it on stderr. Both are overridable, since the first question
# about a misbehaving machine is whether it also misbehaves under plain TCG.
ACCEL="${SO2_ACCEL:-}"
CPU="${SO2_CPU:-}"
if [ -z "$ACCEL" ]; then
    # What QEMU supports is not what works here. -accel help lists what the
    # binary was built with, and a readable /dev/kvm says nothing about
    # virtualisation actually being available. So start KVM once and quit. Inside
    # a VM without nesting, in a container, or on WSL2, all of that can look
    # right and still fail, and the fleet would then ask for -cpu host, which
    # needs KVM, killing all five machines on the evaluator's computer.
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
    for pid in ${PIDS[@]+"${PIDS[@]}"} ${RSU_PIDS[@]+"${RSU_PIDS[@]}"}; do
        kill "$pid" 2>/dev/null || true
    done
}
trap stop_fleet EXIT

rm -rf "$LOGS"
mkdir -p "$LOGS"

# loglevel=6 keeps NOTICE and above, which still includes the kernel banner the
# check below matches, and drops the INFO chatter. Not cosmetic: printk writes
# straight to the serial port while the application's line is still going through
# the tty, so an INFO message can land in the middle of a marker this script
# parses. It is rare and it did happen. The parser below also recovers from it.
# One machine of the fleet: its id, the name its capture and log take, and the
# quadrant it is put in. The GPS driver reads the last off the command line.
# exec, so the background job is timeout itself: stopping that PID stops the
# machine, where stopping the subshell would leave it running on the bus.
boot() {
    exec timeout --signal=KILL "$TIMEOUT" \
        qemu-system-x86_64 \
        -machine q35 -m 128M -smp 1 -nographic \
        -accel "$ACCEL" -cpu "$CPU" \
        -kernel vm/x86_64-starter/bzImage -initrd "$IMAGE" \
        -append "console=ttyS0 loglevel=6 root=/dev/ram rdinit=/init so2.vm_id=$1 so2.quadrant=$3" \
        -netdev socket,id=net0,mcast="$MCAST" \
        -device virtio-net-pci,netdev=net0,mac="$(printf '02:00:00:00:00:%02x' "$1")" \
        -object filter-dump,id=dump0,netdev=net0,file="$LOGS/$2.pcap" \
        -serial "file:$LOGS/$2.log" -monitor none
}

# The RSUs are stopped on purpose at the end, and QEMU says so on stderr.
for quadrant in $(seq 1 "$RSU_COUNT"); do
    boot "$((RSU_FIRST_ID + quadrant - 1))" "rsu$quadrant" "$quadrant" 2>/dev/null &
    RSU_PIDS+=($!)
done
for id in $(seq 1 "$VM_COUNT"); do
    boot "$id" "vm$id" "${QUADRANTS[id - 1]}" &
    PIDS+=($!)
done
# The central RSU is in no quadrant, so it is not told one.
boot "$CENTRAL_ID" central "" 2>/dev/null &
RSU_PIDS+=($!)
echo "fleet: $VM_COUNT vehicles in quadrants ${QUADRANTS[*]}, $RSU_COUNT RSUs and the central RSU running on $MCAST, accelerator $ACCEL, cpu $CPU"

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
for pid in "${RSU_PIDS[@]}"; do
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
done
RSU_PIDS=()
trap - EXIT

if [ "$unfinished" -ne 0 ]; then
    exit 1
fi

if ! grep -aq 'RSU ready central' "$LOGS/central.log"; then
    echo "fleet: the central RSU never came up; see $LOGS/central.log" >&2
    exit 1
fi
for quadrant in $(seq 1 "$RSU_COUNT"); do
    if ! grep -aq "RSU ready quad=$quadrant" "$LOGS/rsu$quadrant.log"; then
        echo "fleet: the RSU of quadrant $quadrant never came up in it; see $LOGS/rsu$quadrant.log" >&2
        exit 1
    fi
done

# Check 1: the kernel that booted is the real-time one supplied with the course.
# The version is matched alongside PREEMPT_RT, since booting some other RT
# bzImage by accident is the first failure the practical guide warns about.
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

# A vehicle powers its machine off however its components ended, so QEMU exits 0
# either way. The application's own status is read here instead.
succeeded=$(grep -hoc 'finished with status 0' "$LOGS"/vm*.log | grep -c '^[1-9]' || true)
if [ "$succeeded" -ne "$VM_COUNT" ]; then
    echo "fleet: only $succeeded of $VM_COUNT vehicles reported every component finishing cleanly" >&2
    exit 1
fi

# Recovers a marker with a kernel message spliced into it. The message starts
# with its own timestamp and runs to the end of the line, so everything from
# there on belongs to it and not to the marker.
KERNEL_TAIL='s/\[[[:space:]]*[0-9]+\.[0-9]+\].*$//'

# A vehicle hears, and is heard by, the machines of its own quadrant and no
# others: the components of the vehicles that share it, and nothing from the
# rest. The vehicles were put in their quadrants at boot, so what each has to
# hear is known. A frame on the bus is no proof that the application on the far
# side processed it. The shell in /init shares the console, so a marker can come
# out with the prompt glued to its front: match the marker, not the whole line.
if ! grep -ho 'RESULT vm=.*' "$LOGS"/vm*.log | tr -d '\r' | sed -E "$KERNEL_TAIL" |
    awk -v vehicles="$VM_COUNT" -v components="$COMPONENTS" -v quads="${QUADRANTS[*]}" '
        BEGIN {
            split(quads, quad, " ")
            for (v = 1; v <= vehicles; v++) {
                same[v] = 0
                who[v] = ""
                for (w = 1; w <= vehicles; w++) {
                    if (quad[w] == quad[v]) {
                        same[v]++
                        if (who[v] != "") {
                            who[v] = who[v] ","
                        }
                        who[v] = who[v] w
                    }
                }
            }
        }
        {
            delete value
            for (i = 1; i <= NF; i++) {
                split($i, pair, "=")
                value[pair[1]] = pair[2]
            }
            v = value["vm"]
            # Where the GPS driver put it is where it is.
            if (value["quad"] != quad[v]) {
                printf "vm%s %s: is in quadrant %s, and was put in %s\n",
                    v, value["role"], value["quad"], quad[v] > "/dev/stderr"
                failures++
            }
            # Every other component of its quadrant heard, local siblings
            # included, and no one else: frames between the components of one VM
            # cross shared memory, and the ones from other vehicles are dropped
            # at the gateway unless they came from the same quadrant.
            if (value["sources"] != same[v] * components - 1) {
                printf "vm%s %s: heard %s of the %d other components of its quadrant\n",
                    v, value["role"], value["sources"],
                    same[v] * components - 1 > "/dev/stderr"
                failures++
            }
            if (value["peers"] != who[v]) {
                printf "vm%s %s: heard vehicles %s, and its quadrant holds %s\n",
                    v, value["role"], value["peers"], who[v] > "/dev/stderr"
                failures++
            }
            # Nothing the library delivered came from another quadrant.
            if (value["foreign"] != "0") {
                printf "vm%s %s: %s messages arrived from another quadrant\n",
                    v, value["role"], value["foreign"] > "/dev/stderr"
                failures++
            }
            # And most of its readings taken. The floor is deliberately loose:
            # the vehicles do not boot together, so one that starts early stops
            # listening before a late one has finished publishing. This catches a
            # component that barely hears a peer, which is a real fault. The
            # exact count is not a property of the library.
            if (value["scarcest"] < value["sent"] / 2) {
                printf "vm%s %s: took only %s readings from some component, of %s\n",
                    value["vm"], value["role"], value["scarcest"],
                    value["sent"] > "/dev/stderr"
                failures++
            }
            # And nothing lost in between, which is the strict half. Booting
            # late shifts the first sequence number a vehicle hears, but it never
            # leaves a hole between two it did hear.
            if (value["gaps"] != 0) {
                printf "vm%s %s: %s readings missing between ones that did arrive\n",
                    value["vm"], value["role"], value["gaps"] > "/dev/stderr"
                failures++
            }
            # The origin the library stamps on a message has to name the port
            # the sender wrote in its payload. Absent from the report, the field
            # reads as empty and fails too.
            if (value["wrong_origin"] != "0") {
                printf "vm%s %s: %s messages arrived with an origin that is not their sender\n",
                    value["vm"], value["role"], value["wrong_origin"] > "/dev/stderr"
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

# The vehicles are agents too, reaching each other through the same end-point
# their components use. That is the one-API-for-every-agent requirement, checked
# rather than asserted: each vehicle has to have heard the other vehicles of its
# quadrant, and only those.
if ! grep -ho 'VEHICLE vm=.*' "$LOGS"/vm*.log | tr -d '\r' | sed -E "$KERNEL_TAIL" |
    awk -v vehicles="$VM_COUNT" -v quads="${QUADRANTS[*]}" '
        BEGIN {
            split(quads, quad, " ")
            for (v = 1; v <= vehicles; v++) {
                others[v] = ""
                for (w = 1; w <= vehicles; w++) {
                    if (w != v && quad[w] == quad[v]) {
                        if (others[v] != "") {
                            others[v] = others[v] ","
                        }
                        others[v] = others[v] w
                    }
                }
            }
        }
        {
            delete value
            for (i = 1; i <= NF; i++) {
                split($i, pair, "=")
                value[pair[1]] = pair[2]
            }
            v = value["vm"]
            if (value["quad"] != quad[v]) {
                printf "vm%s: the vehicle is in quadrant %s, and was put in %s\n",
                    v, value["quad"], quad[v] > "/dev/stderr"
                failures++
            }
            if (value["who"] != others[v]) {
                printf "vm%s: the vehicle itself heard vehicles [%s], and its quadrant holds [%s]\n",
                    v, value["who"], others[v] > "/dev/stderr"
                failures++
            }
            if (value["foreign"] != "0") {
                printf "vm%s: the vehicle itself got %s messages from another quadrant\n",
                    v, value["foreign"] > "/dev/stderr"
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

# The RSU of a quadrant hears the vehicles of that quadrant and no others, and
# one that has no vehicle hears none.
for quadrant in $(seq 1 "$RSU_COUNT"); do
    want=$(for id in $(seq 1 "$VM_COUNT"); do
        if [ "${QUADRANTS[id - 1]}" = "$quadrant" ]; then
            echo "$quadrant:$id"
        fi
    done | sort -u | tr '\n' ' ')
    heard=$(grep -aho 'RSU HEARD quad=[0-9]* vehicle=[0-9]*' "$LOGS/rsu$quadrant.log" | tr -d '\r' |
        sed -E 's/.*quad=([0-9]+) vehicle=([0-9]+)/\1:\2/' | sort -u | tr '\n' ' ')
    if [ "$heard" != "$want" ]; then
        echo "fleet: the RSU of quadrant $quadrant heard [$heard] as quadrant:vehicle, and its quadrant holds [$want]" >&2
        exit 1
    fi
done

# Every vehicle takes its time from the RSU of its own quadrant, and each of
# those RSUs from the central one.
for id in $(seq 1 "$VM_COUNT"); do
    master=$(grep -ao "PTP vm=$id synchronized .*master=[0-9]*" "$LOGS/vm$id.log" | tr -d '\r' |
        sed -E 's/.*master=([0-9]+).*/\1/' | head -n 1)
    want=$((RSU_FIRST_ID + QUADRANTS[id - 1] - 1))
    if [ "$master" != "$want" ]; then
        echo "fleet: vm$id, in quadrant ${QUADRANTS[id - 1]}, synchronised to machine '$master', and its RSU is $want" >&2
        exit 1
    fi
done
for quadrant in $(seq 1 "$RSU_COUNT"); do
    rsu=$((RSU_FIRST_ID + quadrant - 1))
    master=$(grep -ao "PTP vm=$rsu synchronized .*master=[0-9]*" "$LOGS/rsu$quadrant.log" | tr -d '\r' |
        sed -E 's/.*master=([0-9]+).*/\1/' | head -n 1)
    if [ "$master" != "$CENTRAL_ID" ]; then
        echo "fleet: the RSU of quadrant $quadrant synchronised to machine '$master', and the central RSU is $CENTRAL_ID" >&2
        exit 1
    fi
done

# What only the guests know: each sensor's latencies, timed from the stamps the
# library put on the answers, and what each vehicle's PTP measured. The analyser
# reads them from here.
grep -ho 'LATENCY vm=.*\|PTP vm=.*' "$LOGS"/vm*.log | tr -d '\r' | sed -E "$KERNEL_TAIL" \
    >"$LOGS/report.txt"

echo "fleet: $EXPECTED components each heard exactly the other components of their quadrant, with no sequence gaps and every origin right"
echo "fleet: each vehicle reached the other vehicles of its quadrant on the same API, and each RSU heard only its own quadrant"
echo "fleet: every vehicle took its time from the RSU of its quadrant, and every RSU from the central one"
