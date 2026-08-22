#!/bin/bash
# One-time (or refresh) setup: copies the course's precompiled kernel
# (bzImage) from a starter kit into vm/. The userspace (BusyBox + our app)
# is built from scratch by the Makefile (see `make vm-image`), not the kit.
set -euo pipefail

KIT_DIR="${1:?usage: ./scripts/setup-vm.sh <path-to-extracted-starter-kit>}"

if [[ ! -f "$KIT_DIR/bzImage" ]]; then
    echo "$KIT_DIR/bzImage not found" >&2
    exit 1
fi

cd "$(dirname "$0")/.."
mkdir -p vm
cp "$KIT_DIR/bzImage" vm/bzImage

echo "Copied bzImage from $KIT_DIR into vm/"
