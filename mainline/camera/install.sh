#!/bin/sh
# Install the A40 camera stack on the phone (run as root from this directory).
# Needs: gcc, dev-python/pillow, dev-libs/libgpiod[tools], qml6 (Qt 6 Declarative),
# a40_physbuf.ko in /lib/modules/$(uname -r)/extra.
set -e
cd "$(dirname "$0")"
install -d /usr/local/lib/a40cam /usr/local/share/a40-camera
install -m 644 a40camlib.py a40cam_data.py /usr/local/lib/a40cam/
install -m 755 a40-camtest.py /usr/local/lib/a40cam/
install -m 755 a40-camd /usr/local/bin/a40-camd
gcc -O2 -fopenmp -Wall -o /usr/local/bin/a40-bayer a40-bayer.c -lm
install -m 644 app/main.qml /usr/local/share/a40-camera/
install -m 755 rootfs/etc/init.d/a40-camd /etc/init.d/a40-camd
install -m 644 rootfs/usr/share/applications/a40-camera.desktop /usr/share/applications/
rc-update add a40-camd default
rc-service a40-camd restart
