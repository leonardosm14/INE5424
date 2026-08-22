#!/bin/bash
# Stops a single vehicle VM started by run-one-vm.sh.
set -euo pipefail

VM_ID="${1:?usage: ./tests/stop-one-vm.sh <id 1-254>}"
MAC=$(printf '02:00:00:00:00:%02x' "$VM_ID")

pkill -f "mac=$MAC" 2>/dev/null || true
