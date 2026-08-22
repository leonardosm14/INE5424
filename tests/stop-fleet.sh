#!/bin/bash
# Kills all vehicle VMs started by run-fleet.sh.
set -euo pipefail

pkill -f 'qemu-system-x86_64.*02:00:00:00:00:' 2>/dev/null || true
