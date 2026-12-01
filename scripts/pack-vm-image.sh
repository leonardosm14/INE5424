#!/bin/bash
# Builds the initramfs the fleet boots: the course image byte for byte, plus a
# second cpio archive holding our application, the drivers it loads and its data
# (the vehicles' traces), all of them under /student. The
# kernel unpacks concatenated archives in order and later entries win, so
# /student/app gets replaced without the supplied image ever being repacked or
# touched.
set -euo pipefail

USAGE="usage: ./scripts/pack-vm-image.sh <static-x86_64-executable> <output-image> <file>..."
APP_INPUT="${1:?$USAGE}"
IMAGE="${2:?$USAGE}"
shift 2
if [ "$#" -eq 0 ]; then
    echo "$USAGE" >&2
    exit 1
fi
FILES=("$@")

cd "$(dirname "$0")/.."

if ! command -v cpio >/dev/null; then
    echo "cpio is required to build the VM image (apt-get install cpio)" >&2
    exit 1
fi

# Checked like cpio above. Without it the two tests below fail, and the message
# would blame the executable for a missing tool.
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

# The staging directory is wiped before being rebuilt, so it must not land in
# vm/, which holds the course starter whose SHA256SUMS answers "did you touch the
# image?". The Makefile always passes build/; this only fires when IMAGE is
# overridden on the command line.
VM_DIR="$(readlink -f -- vm)"
STAGE_DIR="$(readlink -f -- "$(dirname "$IMAGE")")"
case "$STAGE_DIR" in
    "$VM_DIR" | "$VM_DIR"/*)
        echo "refusing to stage in $STAGE_DIR: vm/ holds the course starter, and" >&2
        echo "this script wipes the staging directory before rebuilding it" >&2
        exit 1
        ;;
esac

STAGE="$IMAGE.rootfs"
rm -rf "$STAGE"
install -D -m 0755 "$APP" "$STAGE/student/app"
LIST=$'student\nstudent/app\n'
for file in "${FILES[@]}"; do
    install -m 0644 "$file" "$STAGE/student/$(basename "$file")"
    LIST+="student/$(basename "$file")"$'\n'
done

(cd "$STAGE" && printf '%s' "$LIST" |
    cpio -o -H newc --owner=0:0 --quiet) > "$IMAGE.app"
cat vm/x86_64-starter/initramfs.cpio "$IMAGE.app" > "$IMAGE"

echo "Packed $IMAGE: course initramfs + $APP_INPUT as /student/app + ${FILES[*]}"
