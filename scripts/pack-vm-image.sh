#!/bin/bash
# Assembles vm/rootfs/ from BusyBox's install output, a generated init
# script and the given app binary, then packs vm/initramfs.cpio.
set -euo pipefail

APP_INPUT="${1:?usage: ./scripts/pack-vm-image.sh <static-x86_64-executable>}"
APP="$(readlink -f -- "$APP_INPUT")"
if [[ ! -f "$APP" || ! -x "$APP" ]]; then
    echo "$APP_INPUT is not an executable file" >&2
    exit 1
fi

cd "$(dirname "$0")/../vm"

if [[ ! -d busybox/_install ]]; then
    echo "busybox/_install not found; run ./scripts/build-busybox.sh first" >&2
    exit 1
fi

rm -rf rootfs
mkdir -p rootfs
cp -r busybox/_install/. rootfs/
mkdir -p rootfs/proc rootfs/sys rootfs/dev rootfs/student
cp "$APP" rootfs/student/app

printf '%s\n' \
    '#!/bin/sh' \
    'mount -t proc proc /proc' \
    'mount -t sysfs sysfs /sys' \
    'mount -t devtmpfs devtmpfs /dev' \
    'ip link set lo up' \
    'ip link set eth0 up 2>/dev/null || true' \
    '/student/app &' \
    'exec setsid cttyhack sh' \
    > rootfs/init
chmod +x rootfs/init

(cd rootfs && find . | cpio -o -H newc) > initramfs.cpio 2>/dev/null

echo "Packed vm/initramfs.cpio with $APP as /student/app"
