#!/bin/bash
# Builds the initramfs the fleet boots: the image supplied by the course, byte
# for byte, plus a second cpio archive holding our application. The kernel
# unpacks concatenated archives in order and later entries win, so /student/app
# is replaced without ever repacking - or modifying - the supplied one.
set -euo pipefail

APP_INPUT="${1:?usage: ./scripts/pack-vm-image.sh <static-x86_64-executable> <output-image>}"
IMAGE="${2:?usage: ./scripts/pack-vm-image.sh <static-x86_64-executable> <output-image>}"

cd "$(dirname "$0")/.."

if ! command -v cpio >/dev/null; then
    echo "cpio is required to build the VM image (apt-get install cpio)" >&2
    exit 1
fi

# Checked like cpio above: without it the two tests below fail, and their message
# would blame the executable for a tool that is not installed.
if ! command -v file >/dev/null; then
    echo "file is required to check the executable before packing it (apt-get install file)" >&2
    exit 1
fi

APP="$(readlink -f -- "$APP_INPUT")"
if ! file "$APP" | grep -q 'x86-64'; then
    echo "$APP_INPUT is not an x86-64 executable" >&2
    exit 1
fi
if ! file "$APP" | grep -q 'statically linked'; then
    echo "$APP_INPUT is not statically linked; the VM has no dynamic loader" >&2
    exit 1
fi

STAGE="$(dirname "$IMAGE")/rootfs"
rm -rf "$STAGE"
install -D -m 0755 "$APP" "$STAGE/student/app"

(cd "$STAGE" && printf 'student\nstudent/app\n' | cpio -o -H newc --owner=0:0 --quiet) \
    > "$IMAGE.app"
cat vm/x86_64-starter/initramfs.cpio "$IMAGE.app" > "$IMAGE"

echo "Packed $IMAGE: course initramfs + $APP_INPUT as /student/app"
