#!/bin/bash
# Boots the fleet: four RSUs (one per quadrant), the central RSU they take their
# time from, and the vehicles, each pinned to a quadrant except one, which
# drives a fixed route from one quadrant into another. An intruder with another
# secret joins one quadrant; nobody may hear it. Waits for the vehicles to
# power off, then checks their serial logs.
set -eu

cd "$(dirname "$0")/.."

IMAGE="${1:?usage: ./tests/run-fleet.sh <initramfs> <logs-dir>}"
LOGS="${2:?usage: ./tests/run-fleet.sh <initramfs> <logs-dir>}"

VM_COUNT="${SO2_VM_COUNT:-15}"
MCAST="${SO2_MCAST:-239.5.4.24:15424}"
QUADRANTS=(${SO2_QUADRANTS:-1 1 2 3 3 4 1 2 3 4 1 2 3 4 1 2})
# vehicle:x0,y0,x1,y1,accel(mm/s^2); empty for no driving vehicle.
ROUTE="${SO2_ROUTE-15:250,250,750,250,3000}"
TIMEOUT="${SO2_TIMEOUT:-180}"
INTRUDER_QUAD="${SO2_INTRUDER_QUAD:-1}"
COMPONENTS=5
RSU_FIRST_ID=250
CENTRAL_ID=254
# Past the fleet, but inside the 32 vehicles the logs' peer masks can name.
INTRUDER_ID=16

die() {
    echo "fleet: $*" >&2
    exit 1
}

command -v qemu-system-x86_64 >/dev/null || die "qemu-system-x86_64 is required"
case "$LOGS" in /* | *..*) die "the logs directory must be inside the repository" ;; esac
[ "$VM_COUNT" -ge 2 ] && [ "$VM_COUNT" -le 15 ] || die "SO2_VM_COUNT must be 2 to 15"
[ "${#QUADRANTS[@]}" -ge "$VM_COUNT" ] || die "SO2_QUADRANTS names fewer than $VM_COUNT quadrants"
QUADRANTS=("${QUADRANTS[@]:0:$VM_COUNT}")
for q in "${QUADRANTS[@]}"; do
    [[ "$q" =~ ^[1-4]$ ]] || die "SO2_QUADRANTS holds '$q'; quadrants are 1 to 4"
done
[[ "$INTRUDER_QUAD" =~ ^[1-4]$ ]] || die "SO2_INTRUDER_QUAD must be 1 to 4"

quadrant_of() {
    if [ "$1" -lt 500 ]; then
        if [ "$2" -lt 500 ]; then echo 1; else echo 4; fi
    else
        if [ "$2" -lt 500 ]; then echo 2; else echo 3; fi
    fi
}

MOVER=0
FROM_QUAD=0
TO_QUAD=0
if [ -n "$ROUTE" ]; then
    [[ "$ROUTE" =~ ^([0-9]+):([0-9]{1,3}),([0-9]{1,3}),([0-9]{1,3}),([0-9]{1,3}),([0-9]+)$ ]] ||
        die "SO2_ROUTE must read vehicle:x0,y0,x1,y1,accel on the 1000 m grid"
    MOVER=${BASH_REMATCH[1]}
    FROM_QUAD=$(quadrant_of "${BASH_REMATCH[2]}" "${BASH_REMATCH[3]}")
    TO_QUAD=$(quadrant_of "${BASH_REMATCH[4]}" "${BASH_REMATCH[5]}")
    [ "$MOVER" -ge 1 ] && [ "$MOVER" -le "$VM_COUNT" ] || die "SO2_ROUTE drives no vehicle of the fleet"
    [ "$FROM_QUAD" != "$TO_QUAD" ] || die "SO2_ROUTE must cross into another quadrant"
    QUADRANTS[MOVER - 1]=$FROM_QUAD
fi

# KVM when it really works, else TCG.
ACCEL="${SO2_ACCEL:-}"
if [ -z "$ACCEL" ]; then
    ACCEL=tcg
    if printf 'quit\n' | timeout 20 qemu-system-x86_64 -machine q35,accel=kvm \
        -display none -monitor stdio -nodefaults >/dev/null 2>&1; then
        ACCEL=kvm
    fi
fi
CPU="${SO2_CPU:-$([ "$ACCEL" = kvm ] && echo host || echo qemu64)}"

PIDS=()
RSU_PIDS=()
stop_fleet() {
    for pid in ${PIDS[@]+"${PIDS[@]}"} ${RSU_PIDS[@]+"${RSU_PIDS[@]}"}; do
        kill "$pid" 2>/dev/null || true
    done
}
trap stop_fleet EXIT

rm -rf "$LOGS"
mkdir -p "$LOGS"

# Drawn per run; the RSUs send their key XORed with it.
SECRET=$(od -An -N8 -tx1 /dev/urandom | tr -d ' \n')
INTRUDER_SECRET=$(od -An -N8 -tx1 /dev/urandom | tr -d ' \n')
[ "$INTRUDER_SECRET" != "$SECRET" ] || die "drew the same secret twice"

# id, log name, placement on the kernel command line, secret
boot() {
    exec timeout --signal=KILL "$TIMEOUT" \
        qemu-system-x86_64 \
        -machine q35 -m 128M -smp 1 -nographic -accel "$ACCEL" -cpu "$CPU" \
        -kernel vm/x86_64-starter/bzImage -initrd "$IMAGE" \
        -append "console=ttyS0 loglevel=6 root=/dev/ram rdinit=/init so2.vm_id=$1 so2.secret=${4:-$SECRET} $3" \
        -netdev socket,id=net0,mcast="$MCAST" \
        -device virtio-net-pci,netdev=net0,mac="$(printf '02:00:00:00:00:%02x' "$1")" \
        -object filter-dump,id=dump0,netdev=net0,file="$LOGS/$2.pcap" \
        -serial "file:$LOGS/$2.log" -monitor none
}

for q in 1 2 3 4; do
    boot "$((RSU_FIRST_ID + q - 1))" "rsu$q" "so2.quadrant=$q" 2>/dev/null &
    RSU_PIDS+=($!)
done
for id in $(seq 1 "$VM_COUNT"); do
    placement="so2.quadrant=${QUADRANTS[id - 1]}"
    [ "$id" = "$MOVER" ] && placement="so2.route=${ROUTE#*:}"
    boot "$id" "vm$id" "$placement" &
    PIDS+=($!)
done
boot "$CENTRAL_ID" central "" 2>/dev/null &
RSU_PIDS+=($!)
# Not in vm*.log, so the checks below never count it; stopped with the RSUs.
boot "$INTRUDER_ID" intruder "so2.quadrant=$INTRUDER_QUAD" "$INTRUDER_SECRET" 2>/dev/null &
RSU_PIDS+=($!)
echo "fleet: $VM_COUNT vehicles in quadrants ${QUADRANTS[*]}, 4 RSUs and the central RSU on $MCAST, $ACCEL"
[ "$MOVER" -ne 0 ] && echo "fleet: vm$MOVER drives from quadrant $FROM_QUAD into $TO_QUAD"
echo "fleet: vm$INTRUDER_ID intrudes on quadrant $INTRUDER_QUAD with another secret"

unfinished=0
for index in "${!PIDS[@]}"; do
    if ! wait "${PIDS[index]}"; then
        echo "fleet: vm$((index + 1)) did not power off within ${TIMEOUT}s" >&2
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
[ "$unfinished" -eq 0 ] || exit 1

grep -aq 'RSU ready central' "$LOGS/central.log" || die "the central RSU never came up"
for q in 1 2 3 4; do
    grep -aq "RSU ready quad=$q" "$LOGS/rsu$q.log" || die "the RSU of quadrant $q never came up"
done
# It took the RSU's key with the wrong secret and sent under it.
grep -aq "PTP vm=$INTRUDER_ID joined quad=$INTRUDER_QUAD" "$LOGS/intruder.log" ||
    die "the intruder never joined quadrant $INTRUDER_QUAD"
[ "$(grep -aho "READY vm=$INTRUDER_ID" "$LOGS/intruder.log" | wc -l)" -eq "$COMPONENTS" ] ||
    die "not every component of the intruder came up"

count() {
    grep -ahc "$1" "$LOGS"/vm*.log | grep -c '^[1-9]' || true
}
[ "$(count '6\.15\.5.*PREEMPT_RT')" -eq "$VM_COUNT" ] || die "not every vehicle booted Linux 6.15.5 PREEMPT_RT"
[ "$(grep -aho 'READY vm=' "$LOGS"/vm*.log | wc -l)" -eq $((VM_COUNT * COMPONENTS)) ] ||
    die "not every component came up"
[ "$(count 'finished with status 0')" -eq "$VM_COUNT" ] || die "not every vehicle finished cleanly"

# A kernel message can land inside a marker; it starts with its timestamp.
markers() {
    grep -aho "\\($1\\).*" "$LOGS"/vm*.log | tr -d '\r' | sed -E 's/\[[[:space:]]*[0-9]+\.[0-9]+\].*$//'
}

# Who shares a quadrant with whom at some point; the driving vehicle shares
# both of its quadrants.
AWK_COMMON='
function meet(v, w) {
    if (v == w) return 1
    if (v == mover) return quad[w] == from_quad || quad[w] == to_quad
    if (w == mover) return quad[v] == from_quad || quad[v] == to_quad
    return quad[w] == quad[v]
}
function parse() {
    delete value
    for (i = 1; i <= NF; i++) {
        split($i, pair, "=")
        value[pair[1]] = pair[2]
    }
}
function complain(text) {
    print text > "/dev/stderr"
    failures++
}
BEGIN { split(quads, quad, " ") }'

fleet_awk() {
    awk -v vehicles="$VM_COUNT" -v components="$COMPONENTS" -v quads="${QUADRANTS[*]}" \
        -v mover="$MOVER" -v from_quad="$FROM_QUAD" -v to_quad="$TO_QUAD" \
        -v intruder_quad="$INTRUDER_QUAD" "$AWK_COMMON $1"
}

# Each component heard exactly the components it shared a quadrant with, every
# one with the right origin, at the period it asked for and nothing foreign.
# The ECU's battery voltage is asked for inside the vehicle only.
markers 'RESULT vm=' | fleet_awk '
{
    parse()
    v = value["vm"]; who = ""; same = 0
    for (w = 1; w <= vehicles; w++) {
        if (meet(v, w)) { same++; who = who (who == "" ? "" : ",") w }
    }
    tag = "vm" v " " value["role"] ": "
    if (v == mover) {
        if (value["start_quad"] != from_quad || value["quad"] != to_quad)
            complain(tag "drove from quadrant " value["start_quad"] " to " value["quad"])
    } else if (value["quad"] != quad[v] || value["start_x"] != value["x"] || value["start_y"] != value["y"]) {
        complain(tag "moved, or is not in quadrant " quad[v])
    }
    # Every component of the vehicles met, but the battery only from its own ECU.
    if (value["sources"] != same * (components - 1))
        complain(tag "heard " value["sources"] " of " same * (components - 1) " components")
    if (value["peers"] != who)
        complain(tag "heard vehicles " value["peers"] ", expected " who)
    # The driving vehicle may read a frame let in just before it crossed.
    if (value["foreign"] > (v == mover ? components : 0))
        complain(tag value["foreign"] " messages from another quadrant")
    # What one source can give in the run at the period asked for. Vehicles
    # boot at different times, so the floor is loose; the ceiling is not,
    # since producers answer at the GCD of all periods and only the drop of
    # the excess keeps a slower consumer at its own.
    asked = value["seconds"] * 1000000 / value["period_us"]
    if (v != mover && !meet(v, mover) && value["scarcest"] < asked / 2)
        complain(tag "took only " value["scarcest"] " responses from some component")
    if (value["most"] > asked * 1.1 + 2)
        complain(tag value["most"] " responses from one component, asked for " asked)
    if (value["wrong_origin"] != "0")
        complain(tag value["wrong_origin"] " responses with a wrong origin")
    reported++
}
END {
    if (reported != vehicles * components) complain("only " reported " components reported")
    exit (failures > 0)
}' || die "component assertions failed"

# Each vehicle's RCU, an agent on the same API, heard the vehicles it shared a
# quadrant with. The gateways sharing the intruder's quadrant dropped its
# frames on the MAC.
markers 'VEHICLE vm=' | fleet_awk '
{
    parse()
    v = value["vm"]; who = ""
    for (w = 1; w <= vehicles; w++) {
        if (w != v && meet(v, w)) who = who (who == "" ? "" : ",") w
    }
    if (value["quad"] != (v == mover ? to_quad : quad[v]))
        complain("vm" v ": ended in quadrant " value["quad"])
    if (value["who"] != who)
        complain("vm" v ": the RCU heard [" value["who"] "], expected [" who "]")
    if (value["foreign"] > (v == mover ? components : 0))
        complain("vm" v ": the RCU got " value["foreign"] " messages from another quadrant")
    if (v != mover && quad[v] == intruder_quad) {
        if (value["rejected"] == 0)
            complain("vm" v ": the gateway rejected no frame of the intruder")
        beside_intruder++
    }
    reported++
}
END {
    if (reported != vehicles) complain("only " reported " vehicles reported")
    if (beside_intruder == 0) complain("no vehicle stayed in the intruder'"'"'s quadrant")
    exit (failures > 0)
}' || die "vehicle assertions failed"

# Each RSU heard the vehicles that were in its quadrant, and no other.
for q in 1 2 3 4; do
    want=$(for id in $(seq 1 "$VM_COUNT"); do
        if { [ "$id" = "$MOVER" ] && { [ "$q" = "$FROM_QUAD" ] || [ "$q" = "$TO_QUAD" ]; }; } ||
            { [ "$id" != "$MOVER" ] && [ "${QUADRANTS[id - 1]}" = "$q" ]; }; then
            echo "$id"
        fi
    done | sort | tr '\n' ' ')
    heard=$(grep -aho 'RSU HEARD quad=[0-9]* vehicle=[0-9]*' "$LOGS/rsu$q.log" | tr -d '\r' |
        sed -E 's/.*vehicle=//' | sort -u | tr '\n' ' ')
    [ "$heard" = "$want" ] || die "the RSU of quadrant $q heard [$heard], expected [$want]"
done

# Every vehicle took its time from the RSU of the quadrant it started in, and
# every RSU from the central one.
master_of() {
    grep -ao "PTP vm=$1 synchronized .*master=[0-9]*" "$2" | tr -d '\r' | sed -E 's/.*master=//' | head -n 1
}
for id in $(seq 1 "$VM_COUNT"); do
    want=$((RSU_FIRST_ID + QUADRANTS[id - 1] - 1))
    [ "$(master_of "$id" "$LOGS/vm$id.log")" = "$want" ] || die "vm$id did not synchronise to RSU $want"
done
for q in 1 2 3 4; do
    [ "$(master_of "$((RSU_FIRST_ID + q - 1))" "$LOGS/rsu$q.log")" = "$CENTRAL_ID" ] ||
        die "the RSU of quadrant $q did not synchronise to the central RSU"
done

# Every vehicle got the key of its quadrant from that quadrant's RSU; the
# driving vehicle also got the one of the quadrant it drove into.
joined() {
    grep -aqo "PTP vm=$1 joined quad=$2 rsu=$((RSU_FIRST_ID + $2 - 1))" "$LOGS/vm$1.log"
}
for id in $(seq 1 "$VM_COUNT"); do
    joined "$id" "${QUADRANTS[id - 1]}" || die "vm$id never got the key of quadrant ${QUADRANTS[id - 1]}"
done
if [ "$MOVER" -ne 0 ]; then
    joined "$MOVER" "$TO_QUAD" || die "vm$MOVER never got the key of quadrant $TO_QUAD"
fi

markers 'LATENCY vm=\|PTP vm=' >"$LOGS/report.txt"

echo "fleet: every component heard exactly those it shared a quadrant with, none faster than it asked"
echo "fleet: every RCU and RSU heard only its quadrant; every clock came from its RSU and the central one"
echo "fleet P6: every vehicle got its quadrant's key from that quadrant's RSU"
echo "fleet P6: nobody heard vm$INTRUDER_ID, and its quadrant's gateways dropped its frames on the MAC"
[ "$MOVER" -ne 0 ] && echo "fleet: vm$MOVER drove from quadrant $FROM_QUAD into $TO_QUAD and was heard in both"
exit 0
