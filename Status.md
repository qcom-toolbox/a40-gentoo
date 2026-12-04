# Main Status

- Device: Samsung Galaxy A40 (SM-A405F, Exynos 7904), running Gentoo Linux arm64 natively (no Android)
- Two kernels: **mainline Linux 7.4** ([`mainline/`](mainline/README.md), status below) and Samsung's downstream
  4.4.177 ([further down](#samsung-44-kernel))

> [!IMPORTANT]
> **This is an unofficial port.** The status below changes often; how each fix works is in the [README](README.md),
> [`mainline/README.md`](mainline/README.md), the kernel patches and the phone config under `rootfs/`.
> Profile `default/linux/arm64/23.0/desktop/plasma`, OpenRC, merged-usr.

✅ works · ⚠️ partly works · ❌ does not work yet

# Mainline Linux 7.4

Tested on 2026-11-28. Plasma Mobile 6.7.6 on Wayland is the default session; Plasma Desktop (Wayland and X11) stays
installed as a fallback.

| Feature | Notes | Status |
|---|---|---|
| 🥾 Boot | S-Boot → uniLoader → Linux 7.4, initramfs → Gentoo/OpenRC. uniLoader shows a "Powered by gentoo" splash ([`mainline/splash`](mainline/splash)) after Samsung's logo, which is built into the signed bootloader | ✅ |
| 🧠 CPU | 8 cores (PSCI). [`a40-cpufreq`](mainline/a40-cpufreq/a40_cpufreq.c) (module, autoloaded) asks Samsung's ACPM firmware for each step: it attaches the FVP plugin, then sends `{domain, kHz, set}` on IPC channel 0 (domain 3 = A53 cpu0-5, 2 = A73 cpu6-7; the APM picks the voltage). A53 208 MHz–1.69 GHz, A73 208 MHz–2.184 GHz (stock limits; measured 1.68 / 2.18 GHz with [`a40-cpuspeed`](mainline/tools/a40-cpuspeed.c)). `ondemand` governor ([`a40-cpufreq.start`](mainline/rootfs/etc/local.d/a40-cpufreq.start)); schedutil stays at the top step on this kernel | ✅ |
| 🌡️ Thermal | [`a40_tmu`](mainline/a40-tmu/a40_tmu.c) (module, loaded at boot) reads the CPU and GPU TMUs (factory trim from TRIMINFO): `cpu-thermal` and `gpu-thermal` zones (also in `sensors`), with step-wise cpufreq throttling of both clusters from 76 °C and 86 °C and an orderly shutdown at 110 °C. Battery temperature (thermistor on ADC channel 1) comes from `a40-charger` as the `battery` zone and the battery's TEMP/HEALTH | ✅ |
| 🧮 RAM | 3.6 GB. `0xbbc00000`-`0xbd800000` (28 MiB) is secure-world RAM that reads as zero: reserved `no-map` in the DT, otherwise compiles crashed at random ([`a40-memscan`](mainline/tools/a40-memscan.c)) | ✅ |
| 💾 Storage | eMMC HS200, ext4 root on userdata | ✅ |
| 🖥️ Display | [`a40-decon`](mainline/a40-decon/a40_decon.c) DRM driver (module, autoloaded): page-flips the DECON window S-Boot set up between DMA buffers from a 64 MiB pool, so KWin renders straight into scanout buffers (no CPU copy). DSI/panel stay as S-Boot left them; blanking switches the backlight off/on. `simpledrm` is the fallback | ✅ |
| 🎮 GPU | Mali-G71 MC2 (r0p0) with Panfrost; Mesa 26.2.7 OpenGL ES 3.1, ~1270 Mpix/s fill ([`a40-gltest`](mainline/tools/a40-gltest.c)). Vulkan (PanVK) installed, untested | ✅ |
| 🪟 Wayland | KWin composites with OpenGL on Panfrost through Mesa's render-only (kmsro) path: `a40-decon` registers as DRM driver `exynos`, so no Mesa override is needed (only on `simpledrm`) | ✅ |
| 📱 Plasma Mobile | 6.7.6 from the local [`a40` overlay](mainline/overlay/README.md), with plasma-keyboard and mobile apps (KClock, KWeather, Elisa, Okular, ...) | ✅ |
| 🔆 Brightness | `/sys/class/backlight/panel` (S6E8FC0 DSI backlight) | ✅ |
| 👆 Touch | Zinitix ZT7548, mainline `zinitix` driver | ✅ |
| ⌨️ On-screen keyboard | plasma-keyboard in Plasma Mobile; Onboard only in the desktop sessions | ✅ |
| 🔘 Buttons | `gpio-keys`, handled by [`a40-buttons`](mainline/rootfs/usr/local/bin/a40-buttons): power = screen on/off, volume up/down = sound volume (passed to KDE through a `uinput` keyboard; `uinput` is an out-of-tree module like ALSA) | ✅ |
| 🔋 Battery | S2MU106 fuel gauge, read-only module [`s2mu106-fg`](mainline/s2mu106-fg/a40_s2mu106_fg.c): level, voltage, current, temperature and health in UPower/Plasma | ✅ |
| 🔌 USB charge | [`a40-charger`](mainline/charger): S2MU106 limits by source (computer port 900 mA in / 1000 mA charge, wall charger 1800/2100 mA), capped by Samsung's battery-temperature limits (1050 mA from 41 °C, 700/300 mA below 15/5 °C, paused from 50 °C and below 0 °C), input-voltage back-off and watchdog feeding (replaces a40-chgwdt). ~0.6 A into the battery from a computer port; the fuel gauge module adds a `usb` power supply so Plasma shows it charging. Wall charger untested | ⚠️ |
| 🔊 Audio | Speaker works as an ALSA card for apps (PipeWire/WirePlumber): [`a40_abox`](mainline/a40-abox) boots Samsung's calliope ABOX firmware on first use and drives RDMA0 -> SIFS1 -> UAIF3 -> SMA1301 amp, with volume (capped at -11.5 dB) and mute. Needs the stock firmware in /lib/firmware/abox/. Main mic works (see Microphone); earpiece and headset not started | ⚠️ |
| 🎙️ Microphone | Main mic records through PipeWire: [`a40_abox`](mainline/a40-abox) powers the COD3035X over ACPM (SPEEDY address 3) and captures MIC1 -> UAIF0 -> NSRC0 -> SIFM0 -> WDMA1 with the firmware's input channel 1. 48 kHz, ~-10 dBFS speech (+20 dB boost, +12 dB ADC gain, no mixer control yet). Other mics and the headset mic not done | ✅ |
| 🛜 WiFi | SCSC mx140 out-of-tree modules, 2.4 + 5 GHz, WPA2 | ✅ |
| 🦷 Bluetooth | SCSC `scsc_bt` + BlueZ; pairing and OBEX file receive | ✅ |
| 📶 Cellular / Calls / SMS | No modem stack | ❌ |
| 🛰️ GPS | Exynos integrated Kepler GNSS (`gnss@ffc00000`, shared-memory IPC, no firmware/open userspace) | ❌ |
| 🧭 Sensors | [Sensors app](mainline/sensors) and `a40-sensord`: LSM6DSL accelerometer + gyroscope (`st_lsm6dsx`), STK3031 proximity (`stk3310`), AMS TCS3701 light and YAS539 magnetometer (read from userspace). All are powered by gpg3-1, now a fixed regulator in the DT. Auto-rotate works: iio-sensor-proxy with the accelerometer mount matrix ([udev rule](mainline/sensors/rootfs/etc/udev/rules.d/61-a40-accel.rules)), read by KWin. Compass and light are not in iio-sensor-proxy (no kernel drivers) | ⚠️ |
| 🫆 Fingerprint | | ❌ |
| 💳 NFC | Samsung S3NRN82 (`0x27` on `gpc2-2`/`gpc2-3`, stock `hsi2c_5`, PMU `0x11c8600c` 26 MHz clock/PD, `gpp6-4` PVDD, `gpp3-2` firm/wake, `gpa1-0` EINT IRQ): [`a40_nfc`](mainline/nfc/driver/a40_nfc.c) exposes `/dev/sec-nfc` (powers chip off on close), [`a40-nfcd`](mainline/nfc/a40-nfcd) / `a40-nfc` speaks NCI 1.0 (FW 14.69.0, NFC-A/B/F discovery, T2T/T4T NDEF & EMV label decoding) with a [Plasma Mobile NFC app](mainline/nfc/app/main.qml). Controller init & RF discovery verified; physical tag tap test pending | ⚠️ |
| 📷 Camera | [Camera app](mainline/camera) for all three cameras: rear S5K2P6 (1×, ~15 fps preview, 1 MP photos), wide S5K5E9 (0.5×, ~14 fps, 1.3 MP) and front S5K2X5 (Selfie, ~9 fps, 4 MP), with auto-exposure; photos go to ~/Pictures/Camera. No ISP firmware: sensor -> MIPI -> CSIS VC0 DMA -> [`a40_physbuf`](mainline/a40-physbuf) ring -> `a40-bayer` -> `a40-camd` service -> QML app. No autofocus (its I2C bus hsi2c_3 is not in the DT); the front runs on one buffer (two froze the phone) | ⚠️ |
| 📳 Vibration | [`a40-haptic`](mainline/haptic): S2MU106 haptic (ERM) motor on gpp0-3, after setting AMPCOEF1 (0x19) to 0x74 like Samsung's driver (S-Boot leaves 0x7f, and the motor does not move). Standard force-feedback device "a40-vibrator", used by feedbackd, so Plasma Mobile haptics vibrate | ✅ |
| 😴 Sleep / wake | [`a40-buttons`](mainline/rootfs/usr/local/bin/a40-buttons) switches the backlight off on power key and suspends (`s2idle`) after 10 s on battery when no audio is active (or via elogind sleep + [`a40-sleep`](mainline/rootfs/etc/elogind/system-sleep/a40-sleep) hook, both waiting for Panfrost to runtime-suspend first). Power key wakes the screen; WLBT MBOX/WDOG IRQs are wakeup sources ([`platform_mif.c`](mainline/scsc/core/platform_mif.c)), so Wi-Fi wakes the SoC for packets instead of crashing after ~20 s and stays up across 30+ s sleeps. No deep sleep (`mem`) yet | ✅ |
| 🔁 Restart / Shut Down | `reboot` (also to recovery/download) works via PMU INFORM3/SWRESET; `poweroff` / Shut Down works via [`a40_poweroff`](mainline/a40-poweroff/a40_poweroff.c) (waits for power key release, then pulls `PS_HOLD` low in `PMU_PS_HOLD_CONTROL` `0x11c8330c` so S2MPU08 powers the rails off) | ✅ |
| 🪵 USB | DWC3 gadget, NCM `usb0` 172.16.42.1 + SSH (keys only) | ✅ |

## Next on mainline

* **PMIC (S2MPU08)**: register access through ACPM channel 2 (the PMIC plugin), now that Linux can talk to ACPM
* **Display**: the DECON frame-done interrupt for real vblank timestamps, panel power-off; later a full
  DECON/DSI/panel driver
* **Charging**: test with a wall charger; a kernel charger driver instead of the userspace watchdog kicker
* **Audio**: the COD3035X codec (earpiece, headset, microphones); haptics, sensors

# Samsung 4.4 kernel

Tested on 2026-11-23.

| Feature | Notes | Status |
|---|---|---|
| 🥾 Boot | Custom kernel + tiny initramfs ([`initramfs/init.c`](initramfs/init.c)) on the boot partition (`mmcblk0p15`), root on userdata (`mmcblk0p32`) | ✅ |
| 🧠 CPU | All 8 cores, `performance` governor at boot; load average sits around 8 from stuck Samsung kernel threads (not real CPU use) | ⚠️ |
| 💾 Storage | eMMC, ext4 root (label `gentoo`) on userdata | ✅ |
| 🖥️ Display | Framebuffer (`fbdev`, ShadowFB), KDE Plasma 6 X11, 2× scaling | ✅ |
| 🎮 GPU | No DRM/KMS on this kernel: no GPU acceleration, no Wayland / Plasma Mobile; Qt Quick uses the software backend | ❌ |
| 🔆 Brightness | | ❌ |
| 👆 Touch | `sec_touchscreen` via libinput | ✅ |
| ⌨️ On-screen keyboard | Onboard (phone layout, flat theme), taskbar toggle; no auto pop-up yet | ⚠️ |
| 🔘 Buttons | | ❌ |
| 🔋 Battery | | ❌ |
| 🔌 USB charge | | ❌ |
| 🔊 Audio | | ❌ |
| 🎙️ Microphone | | ❌ |
| 🛜 WiFi | Samsung SCSC `scsc_wlbt`, NetworkManager; connects, but internet drops after about 30 s | ⚠️ |
| 🦷 Bluetooth | | ❌ |
| 📶 Cellular Data | No modem stack | ❌ |
| 📞 Calls | No modem stack | ❌ |
| ✉️ SMS | No modem stack | ❌ |
| 🛰️ GPS | | ❌ |
| 🧭 Sensors | LSM6DSL accelerometer (i2c_6, 0x6b) is in the DT and `st_lsm6dsx` is built in, but the sensor rail is off: SCL/SDA read 0 V. Its LDO is on the S2MPU08 PMIC, which is reached through ACPM. [`iio-sensor-proxy`](mainline/overlay/sys-apps/iio-sensor-proxy) is packaged for auto-rotate | ❌ |
| 🫆 Fingerprint | | ❌ |
| 💳 NFC | | ❌ |
| 📷 Camera | | ❌ |
| 📳 Vibration | | ❌ |
| 😴 Sleep / wake | | ❌ |
| 🔁 Restart / Shut Down | From the Plasma menu (elogind on cgroup v1); Restart works, Shut Down reboots the phone instead of powering off | ⚠️ |
| 🪵 USB | NCM network gadget (phone `172.16.42.1`, PC `172.16.42.2`) + SSH (keys only) | ✅ |

# Detailed status

## 🖥️ Desktop

### Various functions of the desktop

| Feature | Notes | Status |
|---|---|---|
| 🔑 Login | SDDM auto-login; a udev rule tags `fb0` as `master-of-seat` so SDDM gets a graphical seat | ✅ |
| 🪟 Session | KDE Plasma 6 on X11 (fbdev) | ✅ |
| 🐢 UI speed | `QT_QUICK_BACKEND=software` instead of llvmpipe; usable, no GPU | ⚠️ |
| ⌨️ Onboard | Works from the taskbar button; auto pop-up needs `dev-qt/qtbase[accessibility]` rebuilt from source | ⚠️ |
| 🔁 Power menu | Restart works; Shut Down reboots the phone instead of powering off; Sleep does not work | ⚠️ |

## 🛜 Networking

### Various functions of networking

| Feature | Notes | Status |
|---|---|---|
| 📡 WiFi driver | `scsc_wlbt`, firmware in `/lib/firmware/postmarketos/mx140/` plus `conf/wlan/mac.txt` | ✅ |
| 🔗 WiFi connection | NetworkManager connects; the internet connection drops after about 30 s | ⚠️ |
| 🔌 USB networking | NCM gadget to the PC, SSH with keys only | ✅ |

## 🧠 Kernel and system

### Various functions of the kernel

| Feature | Notes | Status |
|---|---|---|
| 🐧 Kernel | Samsung downstream 4.4.177 with postmarketOS `linux-samsung-a40` patches + local changes | ✅ |
| 💥 Panic handler | Logs and does a normal restart; reboot mode cleared on plain reboot | ✅ |
| 🧩 udev | `sys-apps/systemd-utils` masked to 255 (newer udev handles no devices on 4.4) | ✅ |
| 🗂️ cgroups | `rc_cgroup_mode="legacy"` + named `openrc` / `elogind` hierarchies so elogind starts | ✅ |
| 🛡️ File capabilities | Broken on this kernel; Portage `bashrc` skips `fcaps` | ❌ |

## 🌄 Future Development

> [!IMPORTANT]
> **Main goal: a mainline kernel, or at least the 6.18 LTS**, in place of Samsung's downstream 4.4.177. That brings
> DRM/KMS (Wayland, Plasma Mobile, GPU acceleration), a current udev / systemd-utils and working file capabilities.

> [!NOTE]
> The rest, roughly in priority order.

* **WiFi**: find why the internet connection drops after about 30 s
* **Onboard**: rebuild `dev-qt/qtbase[accessibility]` so the keyboard pops up on text fields
* **Shut Down**: power the phone off instead of rebooting
* **Hardware support**: brightness, buttons, battery and charging, audio, Bluetooth, GPS, sensors, fingerprint, NFC, camera, vibration, sleep / wake
* **Kernel**: the stuck Samsung kernel threads behind the load average of ~8
