#!/bin/bash
# Boots the fleet on a private multicast bus, plus the four RSUs, one fixed in
# each quadrant, every vehicle in a quadrant takes its time from. The vehicles
# are put in quadrants at boot, so the run is reproducible: what each of them
# has to hear follows from who shares its quadrant. One of them drives instead:
# it follows a route given at boot, accelerating from rest out of one quadrant
# into another, so what it hears, and who hears it, changes halfway through the
# run, and the test knows exactly how. It waits for the vehicles to
# finish. Each vehicle powers itself
# off once its components are done, so the test ends on an event and never on a
# timer; the RSUs have nothing to finish and are stopped once the vehicles are
# all done. Only the QEMU processes started here are ever stopped, and every
# assertion is checked against the serial logs.
set -eu

cd "$(dirname "$0")/.."

IMAGE="${1:?usage: ./tests/run-fleet.sh <initramfs> <logs-dir>}"
LOGS="${2:?usage: ./tests/run-fleet.sh <initramfs> <logs-dir>}"

VM_COUNT="${SO2_VM_COUNT:-15}"
MCAST="${SO2_MCAST:-239.5.4.24:15424}"
# The quadrant of vehicle 1, 2, 3... With 15 vehicles: 5 in the first, 3 in the
# second, 4 in the third, 3 in the fourth.
QUADRANTS=(${SO2_QUADRANTS:-1 1 2 3 3 4 1 2 3 4 1 2 3 4 1 2})
# The vehicle that drives, and its route: from x0,y0 to x1,y1 in metres, at an
# acceleration in mm/s^2. At 3 m/s^2 over 500 m it crosses into the next
# quadrant about 13 s after its PTP starts, halfway through its 20 readings.
# Empty, every vehicle stays where it is put.
ROUTE="${SO2_ROUTE-15:250,250,750,250,3000}"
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
    echo "SO2_VM_COUNT is $VM_COUNT, and the application records up to 15 vehicles + the RSU" >&2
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

# The quadrant of a point, as lib/include/position.h works it out.
quadrant_of() {
    if [ "$1" -lt 500 ]; then
        if [ "$2" -lt 500 ]; then echo 1; else echo 4; fi
    else
        if [ "$2" -lt 500 ]; then echo 2; else echo 3; fi
    fi
}

# The driving vehicle leaves its quadrant for another one. MOVER=0 is no vehicle.
MOVER=0
FROM_QUAD=0
TO_QUAD=0
if [ -n "$ROUTE" ]; then
    if ! [[ "$ROUTE" =~ ^([0-9]+):([0-9]+),([0-9]+),([0-9]+),([0-9]+),([0-9]+)$ ]]; then
        echo "SO2_ROUTE is '$ROUTE', and it has to read vehicle:x0,y0,x1,y1,accel" >&2
        exit 1
    fi
    MOVER=${BASH_REMATCH[1]}
    for coordinate in 2 3 4 5; do
        if [ "${BASH_REMATCH[coordinate]}" -ge 1000 ]; then
            echo "SO2_ROUTE leaves the 1000 m grid" >&2
            exit 1
        fi
    done
    FROM_QUAD=$(quadrant_of "${BASH_REMATCH[2]}" "${BASH_REMATCH[3]}")
    TO_QUAD=$(quadrant_of "${BASH_REMATCH[4]}" "${BASH_REMATCH[5]}")
    if [ "$MOVER" -lt 1 ] || [ "$MOVER" -gt "$VM_COUNT" ]; then
        echo "SO2_ROUTE drives vehicle $MOVER, and there are $VM_COUNT" >&2
        exit 1
    fi
    if [ "$FROM_QUAD" = "$TO_QUAD" ]; then
        echo "SO2_ROUTE stays in quadrant $FROM_QUAD, and it is there to cross into another" >&2
        exit 1
    fi
    # The table names where every vehicle starts, the driving one included.
    QUADRANTS[MOVER - 1]=$FROM_QUAD
fi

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
# One machine of the fleet: its id, the name its capture and log take, and where
# it is put, a quadrant or a route. The GPS driver reads that off the command line.
# exec, so the background job is timeout itself: stopping that PID stops the
# machine, where stopping the subshell would leave it running on the bus.
boot() {
    exec timeout --signal=KILL "$TIMEOUT" \
        qemu-system-x86_64 \
        -machine q35 -m 128M -smp 1 -nographic \
        -accel "$ACCEL" -cpu "$CPU" \
        -kernel vm/x86_64-starter/bzImage -initrd "$IMAGE" \
        -append "console=ttyS0 loglevel=6 root=/dev/ram rdinit=/init so2.vm_id=$1 $3" \
        -netdev socket,id=net0,mcast="$MCAST" \
        -device virtio-net-pci,netdev=net0,mac="$(printf '02:00:00:00:00:%02x' "$1")" \
        -object filter-dump,id=dump0,netdev=net0,file="$LOGS/$2.pcap" \
        -serial "file:$LOGS/$2.log" -monitor none
}

# The RSUs are stopped on purpose at the end, and QEMU says so on stderr.
for quadrant in $(seq 1 "$RSU_COUNT"); do
    boot "$((RSU_FIRST_ID + quadrant - 1))" "rsu$quadrant" "so2.quadrant=$quadrant" 2>/dev/null &
    RSU_PIDS+=($!)
done
for id in $(seq 1 "$VM_COUNT"); do
    placement="so2.quadrant=${QUADRANTS[id - 1]}"
    if [ "$id" = "$MOVER" ]; then
        placement="so2.route=${ROUTE#*:}"
    fi
    boot "$id" "vm$id" "$placement" &
    PIDS+=($!)
done
# The central RSU is in no quadrant, so it is not told one.
boot "$CENTRAL_ID" central "" 2>/dev/null &
RSU_PIDS+=($!)
echo "fleet: $VM_COUNT vehicles in quadrants ${QUADRANTS[*]}, $RSU_COUNT RSUs and the central RSU running on $MCAST, accelerator $ACCEL, cpu $CPU"
if [ "$MOVER" -ne 0 ]; then
    echo "fleet: vm$MOVER drives from quadrant $FROM_QUAD into quadrant $TO_QUAD along ${ROUTE#*:}"
fi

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
    awk -v vehicles="$VM_COUNT" -v components="$COMPONENTS" -v quads="${QUADRANTS[*]}" \
        -v mover="$MOVER" -v from_quad="$FROM_QUAD" -v to_quad="$TO_QUAD" '
        # The same as meet() in the script: the driving vehicle shares both of
        # its quadrants with everyone in them.
        function meet(v, w) {
            if (v == w) return 1
            if (v == mover) return quad[w] == from_quad || quad[w] == to_quad
            if (w == mover) return quad[v] == from_quad || quad[v] == to_quad
            return quad[w] == quad[v]
        }
        BEGIN {
            split(quads, quad, " ")
            for (v = 1; v <= vehicles; v++) {
                same[v] = 0
                who[v] = ""
                for (w = 1; w <= vehicles; w++) {
                    if (meet(v, w)) {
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
            driving = (v == mover)
            # Where the GPS driver put it is where it is, from the first reading
            # to the report. The driving one started in one quadrant and is in
            # the other by the end, having really moved.
            if (driving) {
                if (value["start_quad"] != from_quad || value["quad"] != to_quad) {
                    printf "vm%s %s: drove from quadrant %s to %s, and was to go from %s to %s\n",
                        v, value["role"], value["start_quad"], value["quad"], from_quad,
                        to_quad > "/dev/stderr"
                    failures++
                }
            } else if (value["quad"] != quad[v] || value["start_quad"] != quad[v] ||
                       value["x"] != value["start_x"] || value["y"] != value["start_y"]) {
                printf "vm%s %s: went from quadrant %s (%s,%s) to %s (%s,%s), and was put in %s\n",
                    v, value["role"], value["start_quad"], value["start_x"], value["start_y"],
                    value["quad"], value["x"], value["y"], quad[v] > "/dev/stderr"
                failures++
            }
            # Every other component it shared a quadrant with heard, local
            # siblings included, and no one else: frames between the components
            # of one VM cross shared memory, and the ones from other vehicles are
            # dropped at the gateway unless they came from the same quadrant.
            if (value["sources"] != same[v] * components - 1) {
                printf "vm%s %s: heard %s of the %d other components it shared a quadrant with\n",
                    v, value["role"], value["sources"],
                    same[v] * components - 1 > "/dev/stderr"
                failures++
            }
            if (value["peers"] != who[v]) {
                printf "vm%s %s: heard vehicles %s, and shared a quadrant with %s\n",
                    v, value["role"], value["peers"], who[v] > "/dev/stderr"
                failures++
            }
            # Nothing the library delivered came from another quadrant. The
            # driving vehicle compares with where it is when it reads, and a
            # frame let in just before it crossed can be read just after.
            limit = 0
            if (driving) limit = components
            if (value["foreign"] > limit) {
                printf "vm%s %s: %s messages arrived from another quadrant\n",
                    v, value["role"], value["foreign"] > "/dev/stderr"
                failures++
            }
            # And most of its readings taken. The floor is deliberately loose:
            # the vehicles do not boot together, so one that starts early stops
            # listening before a late one has finished publishing. This catches a
            # component that barely hears a peer, which is a real fault. The
            # exact count is not a property of the library. The driving vehicle
            # and the ones it passes only share part of the run, by design.
            passed = driving || meet(v, mover)
            if (!passed && value["scarcest"] < value["sent"] / 2) {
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
    awk -v vehicles="$VM_COUNT" -v quads="${QUADRANTS[*]}" -v components="$COMPONENTS" \
        -v mover="$MOVER" -v from_quad="$FROM_QUAD" -v to_quad="$TO_QUAD" '
        function meet(v, w) {
            if (v == w) return 1
            if (v == mover) return quad[w] == from_quad || quad[w] == to_quad
            if (w == mover) return quad[v] == from_quad || quad[v] == to_quad
            return quad[w] == quad[v]
        }
        BEGIN {
            split(quads, quad, " ")
            for (v = 1; v <= vehicles; v++) {
                others[v] = ""
                for (w = 1; w <= vehicles; w++) {
                    if (w != v && meet(v, w)) {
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
            where = quad[v]
            if (v == mover) where = to_quad
            if (value["quad"] != where) {
                printf "vm%s: the vehicle ended in quadrant %s, and was to end in %s\n",
                    v, value["quad"], where > "/dev/stderr"
                failures++
            }
            if (value["who"] != others[v]) {
                printf "vm%s: the vehicle itself heard vehicles [%s], and shared a quadrant with [%s]\n",
                    v, value["who"], others[v] > "/dev/stderr"
                failures++
            }
            limit = 0
            if (v == mover) limit = components
            if (value["foreign"] > limit) {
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

# The RSU of a quadrant hears the vehicles that were in that quadrant and no
# others, the driving one in both of its quadrants, and one that has no vehicle
# hears none.
for quadrant in $(seq 1 "$RSU_COUNT"); do
    want=$(for id in $(seq 1 "$VM_COUNT"); do
        if [ "$id" = "$MOVER" ]; then
            if [ "$quadrant" = "$FROM_QUAD" ] || [ "$quadrant" = "$TO_QUAD" ]; then
                echo "$quadrant:$id"
            fi
        elif [ "${QUADRANTS[id - 1]}" = "$quadrant" ]; then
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

# Every vehicle takes its time from the RSU of the quadrant it starts in, and
# each of those RSUs from the central one.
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
if [ "$MOVER" -ne 0 ]; then
    echo "fleet: vm$MOVER drove from quadrant $FROM_QUAD into $TO_QUAD mid-run, heard both and was heard by both, and the vehicles that stayed never moved"
fi
