#!/bin/sh
# Install the A40 vibration service (run as root from this directory). Needs gcc.
set -e
cd "$(dirname "$0")"
gcc -O2 -Wall -o /usr/local/bin/a40-haptic a40-haptic.c
gcc -O2 -Wall -o /usr/local/bin/a40-vibrate a40-vibrate.c
install -m 755 rootfs/etc/init.d/a40-haptic /etc/init.d/a40-haptic
install -m 644 rootfs/etc/udev/rules.d/70-a40-vibrator.rules /etc/udev/rules.d/
udevadm control --reload
rc-update add a40-haptic default
rc-service a40-haptic restart
