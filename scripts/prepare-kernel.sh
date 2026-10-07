#!/bin/bash
# Prepares the kernel source the clock driver is built against: Linux 6.15.5,
# the kernel the VMs boot, configured with the starter's own kernel.config. Only
# modules_prepare runs, which builds the headers and tools a module needs and
# not the kernel itself. make never runs this, since it downloads: make stops
# and points here when the tree is missing.
#
#   ./scripts/prepare-kernel.sh [directory]     default: ~/linux-6.15.5
#
# On a host that is not x86_64, pass the cross toolchain's prefix:
#   CROSS_COMPILE=x86_64-linux-gnu- ./scripts/prepare-kernel.sh
set -euo pipefail

cd "$(dirname "$0")/.."
CONFIG="$PWD/vm/x86_64-starter/kernel.config"
KDIR="${1:-$HOME/linux-6.15.5}"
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
if [ ! -d "$KDIR" ]; then
    curl -fsSL -o "$PARENT/$TARBALL" "https://cdn.kernel.org/pub/linux/kernel/v6.x/$TARBALL"
    echo "$SHA256  $PARENT/$TARBALL" | sha256sum -c --quiet
    mkdir "$KDIR"
    tar -xf "$PARENT/$TARBALL" -C "$KDIR" --strip-components=1
    rm "$PARENT/$TARBALL"
fi

cp "$CONFIG" "$KDIR/.config"
make -C "$KDIR" ARCH=x86_64 CROSS_COMPILE="${CROSS_COMPILE:-}" olddefconfig
make -C "$KDIR" ARCH=x86_64 CROSS_COMPILE="${CROSS_COMPILE:-}" -j"$(nproc)" modules_prepare

echo "Prepared $KDIR. Build with: make KDIR=$KDIR"
