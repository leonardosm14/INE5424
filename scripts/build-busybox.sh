#!/bin/bash
# Clones (if needed) and natively builds a minimal static BusyBox userspace
# for the VMs. No cross-compiler needed: host and guest are both x86_64.
set -euo pipefail

cd "$(dirname "$0")/../vm"

JOBS="$(nproc 2>/dev/null || echo 4)"

if [[ ! -d busybox ]]; then
    git clone https://github.com/mirror/busybox.git busybox
fi

cd busybox
make -j"$JOBS" defconfig
sed -i 's/# CONFIG_STATIC is not set/CONFIG_STATIC=y/' .config
sed -i 's/CONFIG_TC=y/CONFIG_TC=n/' .config
sed -i 's/CONFIG_MD5SUM=y/CONFIG_MD5SUM=n/' .config
sed -i 's/CONFIG_SHA1SUM=y/CONFIG_SHA1SUM=n/' .config
sed -i 's/CONFIG_SHA1_HWACCEL=y/CONFIG_SHA1_HWACCEL=n/' .config
sed -i 's/CONFIG_FEATURE_MD5_SHA1_SUM_CHECK=y/CONFIG_FEATURE_MD5_SHA1_SUM_CHECK=n/' .config
sed -i 's/CONFIG_FEATURE_HTTPD_AUTH_MD5=y/CONFIG_FEATURE_HTTPD_AUTH_MD5=n/' .config
make -j"$JOBS"
make -j"$JOBS" install

touch .built
echo "BusyBox built and installed into vm/busybox/_install"
