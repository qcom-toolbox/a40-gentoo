# A40 sensors (mainline)

| Sensor | Chip | Bus (stock name) | Linux |
|---|---|---|---|
| Accelerometer + gyroscope | ST LSM6DSL | i2c_6 0x6b | `st_lsm6dsx` (built in), IIO |
| Proximity | Sensortek STK3031 (ID 0x36) | i2c_5 0x47 | `stk3310` module (logs "unknown chip id"), instantiated by `a40-sensord` |
| Ambient / colour light | AMS TCS3701 (ID 0x18) | i2c_5 0x39 | no mainline driver: read by `a40-sensord` |
| Magnetometer | Yamaha YAS539 (ID 0x08) | i2c_6 0x2e | no mainline driver: read by `a40-sensord` |

**Power:** all of them hang off one switched supply, **gpg3-1**. The stock board drives
it high in its pinctrl initial-state, and no driver names it. With it low, both sensor
buses are clamped to 0 V by the unpowered chips; every S2MPU08 rail was already on.
The device tree now has it as the always-on fixed regulator `sensor_vdd`
(`../kernel/exynos7885-a40.dts`; `sensor-addon.dtsi` is the same change as an add-on
for the boot image built from the stock-derived DT), and enables stock i2c_5.

## Pieces

- `a40-sensord` (+ `rootfs/etc/init.d/a40-sensord`): root service, JSON on
  `http://127.0.0.1:8643/sensors` with accel (m/s²), gyro (rad/s), proximity (raw),
  light (six TCS3701 channels, raw counts) and magnetometer (µT, uncalibrated).
  - Sets the LSM6DSL to 416 Hz: `st_lsm6dsx` powers the chip up for every sysfs read,
    which takes ~340 ms per value at the default 12.5 Hz and ~25 ms at 416 Hz.
  - TCS3701: PON+AEN, ATIME 64 x ASTEP 999 (~178 ms), default gain; YAS539: Samsung's
    reset/coil sequence, single measurements, sensitivity correction and
    `xy1y2_to_xyz`. Both are idled after 5 s without requests.
- `app/main.qml`: the Sensors app (`qml6`, launcher entry
  `rootfs/usr/share/applications/a40-sensors.desktop`): spirit level, gyro bars,
  compass with figure-8 hard-iron calibration, light level and channels,
  near/far proximity.
- `rootfs/etc/udev/rules.d/61-a40-accel.rules`: auto-rotate. Gives the
  accelerometer an `ACCEL_MOUNT_MATRIX` (`0, 1, 0; 1, 0, 0; 0, 0, -1`) for
  [iio-sensor-proxy](../overlay/sys-apps/iio-sensor-proxy), which KWin reads over
  D-Bus (`net.hadess.SensorProxy`) to rotate the screen. iio-sensor-proxy's frame
  (`orientation.c`: upright = y < 0, left edge up = x > 0, face up = z > 0) is the
  Android frame turned 180° about z, so x and y are the stock matrix negated.
  Checked with `monitor-sensor --accel`: normal, left-up, right-up, bottom-up and
  face-up all match, and Plasma Mobile rotates the screen.
- `install.sh`: installs the service, the app and the auto-rotate rule, and
  enables iio-sensor-proxy (emerge `sys-apps/iio-sensor-proxy` from the a40 overlay first).

## Not done yet

- Magnetometer and light for iio-sensor-proxy (the YAS539 and TCS3701 have no
  kernel drivers, so the compass and auto-brightness are only in the Sensors app).
- Lux calibration of the TCS3701 (Samsung uses per-channel coefficients and a
  FIFO-based flicker path) and a proper proximity threshold.
- Kernel drivers for the TCS3701 and YAS539, interrupts for proximity.
