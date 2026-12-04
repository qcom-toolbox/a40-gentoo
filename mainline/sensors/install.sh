#!/bin/sh
# Install the A40 sensor service and Sensors app on the phone (run as root from this directory).
# Needs: the A40 device tree with the sensor_vdd regulator (gpg3-1) and stock i2c_5
# enabled, stk3310.ko in /lib/modules/$(uname -r)/extra, qml6.
set -e
cd "$(dirname "$0")"
install -m 755 a40-sensord /usr/local/bin/a40-sensord
install -d /usr/local/share/a40-sensors
install -m 644 app/main.qml /usr/local/share/a40-sensors/
install -m 755 rootfs/etc/init.d/a40-sensord /etc/init.d/a40-sensord
install -m 644 rootfs/usr/share/applications/a40-sensors.desktop /usr/share/applications/
rc-update add a40-sensord default
rc-service a40-sensord restart
# auto-rotate: accelerometer mount matrix + iio-sensor-proxy (a40 overlay)
install -m 644 rootfs/etc/udev/rules.d/61-a40-accel.rules /etc/udev/rules.d/
udevadm control --reload
udevadm trigger -s iio
if [ -x /usr/libexec/iio-sensor-proxy ]; then
	rc-update add iio-sensor-proxy default
	rc-service iio-sensor-proxy restart
else
	echo "install sys-apps/iio-sensor-proxy (a40 overlay) for auto-rotate"
fi
