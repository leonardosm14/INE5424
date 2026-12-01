#!/bin/bash
# Boots the fleet with every vehicle replaying its Artery trace (so2.trace=1).
set -eu

cd "$(dirname "$0")/.."

IMAGE="${1:?usage: ./tests/run-simulation.sh <initramfs> <logs-dir>}"
LOGS="${2:?usage: ./tests/run-simulation.sh <initramfs> <logs-dir>}"
SIM_LOGS="$LOGS/simulation"

VM_COUNT=15
MCAST="${SO2_MCAST:-239.5.4.25:15425}"
TIMEOUT="${SO2_TIMEOUT:-180}"
COMPONENTS=5
RSU_FIRST_ID=250
CENTRAL_ID=254
# The traces cross their boundaries early; later crossings may come after the
# components have stopped. Rows are 100 ms apart.
CHECKED_ROWS=150

die() {
    echo "simulation: $*" >&2
    exit 1
}

command -v qemu-system-x86_64 >/dev/null || die "qemu-system-x86_64 is required"
case "$LOGS" in /* | *..*) die "the logs directory must be inside the repository" ;; esac
for n in $(seq 0 $((VM_COUNT - 1))); do
    [ -f "app/dataset/vehicle_$n.csv" ] || die "app/dataset/vehicle_$n.csv is missing (scripts/extract-trace.sh)"
done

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

rm -rf "$SIM_LOGS"
mkdir -p "$SIM_LOGS"
SECRET=$(od -An -N8 -tx1 /dev/urandom | tr -d ' \n')

# id, log name, placement on the kernel command line
boot() {
    exec timeout --signal=KILL "$TIMEOUT" \
        qemu-system-x86_64 \
        -machine q35 -m 128M -smp 1 -nographic -accel "$ACCEL" -cpu "$CPU" \
        -kernel vm/x86_64-starter/bzImage -initrd "$IMAGE" \
        -append "console=ttyS0 loglevel=6 root=/dev/ram rdinit=/init so2.vm_id=$1 so2.secret=$SECRET $3" \
        -netdev socket,id=net0,mcast="$MCAST" \
        -device virtio-net-pci,netdev=net0,mac="$(printf '02:00:00:00:00:%02x' "$1")" \
        -object filter-dump,id=dump0,netdev=net0,file="$SIM_LOGS/$2.pcap" \
        -serial "file:$SIM_LOGS/$2.log" -monitor none
}

for q in 1 2 3 4; do
    boot "$((RSU_FIRST_ID + q - 1))" "rsu$q" "so2.quadrant=$q" 2>/dev/null &
    RSU_PIDS+=($!)
done
for id in $(seq 1 "$VM_COUNT"); do
    boot "$id" "vm$id" "so2.trace=1" &
    PIDS+=($!)
done
boot "$CENTRAL_ID" central "" 2>/dev/null &
RSU_PIDS+=($!)
echo "simulation: booting $VM_COUNT vehicles, 4 quadrant RSUs and the central RSU on $MCAST ($ACCEL), each vehicle replaying its Artery trace"

unfinished=0
for index in "${!PIDS[@]}"; do
    if ! wait "${PIDS[index]}"; then
        echo "simulation: vm$((index + 1)) did not power off within ${TIMEOUT}s" >&2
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

# A kernel message can land inside a marker; it starts with its timestamp.
markers() {
    grep -aho "\\($1\\).*" "$2" | tr -d '\r' | sed -E 's/\[[[:space:]]*[0-9]+\.[0-9]+\].*$//'
}

# The quadrants the CSV puts a vehicle in over its first rows, as the library
# sees them: the map moved by Trace::OFFSET onto the grid, metres rounded.
quadrants_of() {
    awk -F, -v rows="$CHECKED_ROWS" 'NR > 1 && NR <= rows + 1 {
        x = int($6 + 310.5); y = int($7 + 310.5)
        print (x < 500 ? (y < 500 ? 1 : 4) : (y < 500 ? 2 : 3))
    }' "$1" | uniq | tr '\n' ' '
}

crossed=0
for id in $(seq 1 "$VM_COUNT"); do
    log="$SIM_LOGS/vm$id.log"
    [ "$(grep -ac "finished with status 0" "$log")" -eq 1 ] || die "vm$id did not finish cleanly"
    [ "$(grep -aho "READY vm=$id " "$log" | wc -l)" -eq "$COMPONENTS" ] || die "not every component of vm$id came up"

    expected=$(echo $(quadrants_of "app/dataset/vehicle_$((id - 1)).csv"))
    # The quadrants it went through, from its own log: where it started, then where each crossing led.
    start=$(markers 'TRACE vm=[0-9]* rows=' "$log" | sed -E 's/.*start_quad=//')
    path="$(echo $start $(markers 'TRACE vm=[0-9]* t_ms=' "$log" | sed -E 's/.*-> //' | tr '\n' ' '))"
    # The first checked rows must be a prefix of what the vehicle really drove.
    case "$path" in
        "$expected"*) ;;
        *) die "vm$id drove through quadrants [$path], the first rows of its trace go through [$expected]" ;;
    esac

    # Every quadrant it entered, it took that quadrant's key from that quadrant's RSU.
    for q in $path; do
        grep -aq "PTP vm=$id joined quad=$q rsu=$((RSU_FIRST_ID + q - 1))" "$log" ||
            die "vm$id never got the key of quadrant $q"
    done

    # And it heard the vehicles of the quadrant it entered: the interests it repeated got there.
    last=${path##* }
    route=$(echo $path | sed 's/ / -> quadrant /g')
    if [ "$(echo $path | wc -w)" -gt 1 ]; then
        crossed=$((crossed + 1))
        heard=$(markers 'RESULT vm=' "$log" | sed -E "s/.* from_quad=([0-9]+),([0-9]+),([0-9]+),([0-9]+) .*/\\$((last))/" |
            awk '$1 > 0 { n++ } END { print n + 0 }')
        [ "$heard" -ge 1 ] || die "vm$id entered quadrant $last and none of its components heard anyone there"
        echo "simulation: vm$id crossed quadrant $route, got the key from rsu$((RSU_FIRST_ID + last - 1)) and $heard of $COMPONENTS components heard vehicles there"
    else
        echo "simulation: vm$id stayed in quadrant $path over the checked rows, as its trace says"
    fi
done
[ "$crossed" -ge 1 ] || die "no vehicle changed quadrant"

echo "simulation: $crossed of $VM_COUNT vehicles changed quadrant on their Artery trace"
echo "simulation: each took the key of the quadrant it entered from that quadrant's RSU, and then heard the vehicles there"
exit 0
