#!/bin/bash
# Boots a single vehicle VM in the background with its own MAC, serial log
# and pcap capture. Shared by run-fleet.sh and the Makefile's per-VM targets.
set -euo pipefail

cd "$(dirname "$0")/.."

VM_ID="${1:?usage: ./tests/run-one-vm.sh <id 1-254>}"
MCAST="${SO2_MCAST:-230.0.0.1:1234}"
MAC=$(printf '02:00:00:00:00:%02x' "$VM_ID")

mkdir -p logs

# Software emulation (TCG, QEMU's default without this) is 10-100x slower
# than real hardware and dominates measured latency; use it when available.
KVM_ARGS=()
if [[ -r /dev/kvm && -w /dev/kvm ]]; then
    KVM_ARGS=(-enable-kvm -cpu host)
    echo "vm$VM_ID: KVM acceleration enabled"
else
    echo "vm$VM_ID: warning: /dev/kvm not accessible, falling back to slow TCG emulation" >&2
fi

# A single vCPU forces the 3 sibling component processes and the virtio-net
# interrupt/TX-completion work to all interleave on one core; under the
# ping/pong broadcast load that starves the TX ring long enough to trip the
# kernel's NETDEV WATCHDOG ("TX timeout"), stalling that VM for seconds.
qemu-system-x86_64 -machine q35 -m 128M -smp 2 -nographic "${KVM_ARGS[@]}" \
    -kernel vm/bzImage -initrd vm/initramfs.cpio \
    -append "console=ttyS0 root=/dev/ram rdinit=/init so2.vm_id=$VM_ID" \
    -netdev socket,id=net$VM_ID,mcast="$MCAST" \
    -device virtio-net-pci,netdev=net$VM_ID,mac="$MAC" \
    -object filter-dump,id=dump$VM_ID,netdev=net$VM_ID,file=logs/vm$VM_ID.pcap \
    -serial file:logs/vm$VM_ID.log -monitor none &

echo "Vehicle $VM_ID booting in background (log: logs/vm$VM_ID.log, pcap: logs/vm$VM_ID.pcap)"
