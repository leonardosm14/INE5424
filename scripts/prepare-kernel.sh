#!/bin/bash
# Prepares the kernel source the clock driver is built against: Linux 6.15.5,
# the kernel the VMs boot, configured with the starter's own kernel.config. Only
# modules_prepare runs, which builds the headers and tools a module needs and
# not the kernel itself. make runs it the first time it needs the driver.
#
#   ./scripts/prepare-kernel.sh [directory]     default: build/linux-6.15.5
#
# On a host that is not x86_64, pass the cross toolchain's prefix:
#   CROSS_COMPILE=x86_64-linux-gnu- ./scripts/prepare-kernel.sh
set -euo pipefail

cd "$(dirname "$0")/.."
CONFIG="$PWD/vm/x86_64-starter/kernel.config"
KDIR="${1:-$PWD/build/linux-6.15.5}"
TARBALL="linux-6.15.5.tar.xz"
# As published in https://cdn.kernel.org/pub/linux/kernel/v6.x/sha256sums.asc
SHA256="2ca707939c14431232649874d438aa58f11b4b127290fa68d164f8bd79c688b5"

missing=()
for tool in curl tar xz make gcc flex bison bc sha256sum; do
    command -v "$tool" >/dev/null || missing+=("$tool")
done
# objtool, which this configuration enables, links against libelf.
echo '#include <gelf.h>' | gcc -E -x c - >/dev/null 2>&1 || missing+=("libelf headers")
if [ "${#missing[@]}" -ne 0 ]; then
    echo "missing: ${missing[*]}" >&2
    echo "  Debian/Ubuntu: apt-get install curl xz-utils make gcc flex bison bc libelf-dev" >&2
    echo "  Fedora/RHEL:   dnf install curl xz make gcc flex bison bc elfutils-libelf-devel" >&2
    exit 1
fi

PARENT="$(dirname "$KDIR")"
mkdir -p "$PARENT"
# Unpacked beside the target and renamed at the end, so a download cut short
# leaves no half tree that the next run would take for a whole one.
if [ ! -d "$KDIR" ]; then
    echo "Fetching Linux 6.15.5, the VMs' kernel, to build the clock driver against (140 MB)"
    rm -rf "$KDIR.partial"
    mkdir "$KDIR.partial"
    curl -fsSL -o "$KDIR.partial/$TARBALL" "https://cdn.kernel.org/pub/linux/kernel/v6.x/$TARBALL"
    echo "$SHA256  $KDIR.partial/$TARBALL" | sha256sum -c --quiet
    tar -xf "$KDIR.partial/$TARBALL" -C "$KDIR.partial" --strip-components=1
    rm "$KDIR.partial/$TARBALL"
    mv "$KDIR.partial" "$KDIR"
fi

cp "$CONFIG" "$KDIR/.config"
make -C "$KDIR" ARCH=x86_64 CROSS_COMPILE="${CROSS_COMPILE:-}" olddefconfig
make -C "$KDIR" ARCH=x86_64 CROSS_COMPILE="${CROSS_COMPILE:-}" -j"$(nproc)" modules_prepare

echo "Prepared $KDIR"
