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
| 🥾 Boot | S-Boot → uniLoader → Linux 7.4, initramfs → Gentoo/OpenRC | ✅ |
| 🧠 CPU | 8 cores (PSCI). No cpufreq driver: the clocks belong to Samsung's ACPM firmware (DVFS domain 3 = A53, 2 = A73, IPC channel 5 served by the FVP plugin). The AP-side IPC layout matches mainline's ACPM driver, but the APM does not act on requests from Linux yet ([`a40-acpm`](mainline/tools/a40-acpm.c)). Cores stay at the S-Boot rate, ~1.0 GHz (A53) / ~1.35 GHz (A73) | ⚠️ |
| 🧮 RAM | 3.6 GB. `0xbbc00000`-`0xbd800000` (28 MiB) is secure-world RAM that reads as zero: reserved `no-map` in the DT, otherwise compiles crashed at random ([`a40-memscan`](mainline/tools/a40-memscan.c)) | ✅ |
| 💾 Storage | eMMC HS200, ext4 root on userdata | ✅ |
| 🖥️ Display | [`a40-decon`](mainline/a40-decon/a40_decon.c) DRM driver (module, autoloaded): page-flips the DECON window S-Boot set up between DMA buffers from a 64 MiB pool, so KWin renders straight into scanout buffers (no CPU copy). DSI/panel stay as S-Boot left them; blanking switches the backlight off/on. `simpledrm` is the fallback | ✅ |
| 🎮 GPU | Mali-G71 MC2 (r0p0) with Panfrost; Mesa 26.2.7 OpenGL ES 3.1, ~1270 Mpix/s fill ([`a40-gltest`](mainline/tools/a40-gltest.c)). Vulkan (PanVK) installed, untested | ✅ |
| 🪟 Wayland | KWin composites with OpenGL on Panfrost through Mesa's render-only (kmsro) path: `a40-decon` registers as DRM driver `exynos`, so no Mesa override is needed (only on `simpledrm`) | ✅ |
| 📱 Plasma Mobile | 6.7.6 from the local [`a40` overlay](mainline/overlay/README.md), with plasma-keyboard and mobile apps (KClock, KWeather, Elisa, Okular, ...) | ✅ |
| 🔆 Brightness | `/sys/class/backlight/panel` (S6E8FC0 DSI backlight) | ✅ |
| 👆 Touch | Zinitix ZT7548, mainline `zinitix` driver | ✅ |
| ⌨️ On-screen keyboard | plasma-keyboard in Plasma Mobile; Onboard only in the desktop sessions | ✅ |
| 🔘 Buttons | Volume up/down, power (`gpio-keys`) | ✅ |
| 🔋 Battery | S2MU106 fuel gauge, read-only module [`s2mu106-fg`](mainline/s2mu106-fg/a40_s2mu106_fg.c): level, voltage, current in UPower/Plasma | ✅ |
| 🔌 USB charge | S2MU106 charger at S-Boot limits (450 mA, 4.35 V): ~300 mA from a computer port. [`a40-chgwdt`](mainline/tools/a40-chgwdt.c) feeds its watchdog, which otherwise stops charging after 80 s; starts at boot | ⚠️ |
| 🔊 Audio | | ❌ |
| 🎙️ Microphone | | ❌ |
| 🛜 WiFi | SCSC mx140 out-of-tree modules, 2.4 + 5 GHz, WPA2 | ✅ |
| 🦷 Bluetooth | SCSC `scsc_bt` + BlueZ; pairing and OBEX file receive | ✅ |
| 📶 Cellular / Calls / SMS | No modem stack | ❌ |
| 🛰️ GPS | | ❌ |
| 🧭 Sensors | LSM6DSL accelerometer (i2c_6, 0x6b) is in the DT and `st_lsm6dsx` is built in, but the sensor rail is off: SCL/SDA read 0 V. Its LDO is on the S2MPU08 PMIC, which is reached through ACPM. [`iio-sensor-proxy`](mainline/overlay/sys-apps/iio-sensor-proxy) is packaged for auto-rotate | ❌ |
| 🫆 Fingerprint | | ❌ |
| 💳 NFC | | ❌ |
| 📷 Camera | | ❌ |
| 📳 Vibration | S2MU106 haptic, no driver yet | ❌ |
| 😴 Sleep / wake | Screen off/on (idle, power key) switches the backlight; idle suspend and resume work (wake by touch or power key); USB and Wi-Fi are down while asleep. Idle screen-off is disabled in `powerdevilrc` | ⚠️ |
| 🔁 Restart / Shut Down | `reboot` (also to recovery/download) works; power off hangs (no PMIC power-off driver) | ⚠️ |
| 🪵 USB | DWC3 gadget, NCM `usb0` 172.16.42.1 + SSH (keys only) | ✅ |

## Next on mainline

* **CPU clocks**: find why the APM ignores IPC from Linux (compare with a 4.4 kernel where cpufreq works), then a
  cpufreq driver on top of mainline's ACPM DVFS protocol
* **PMIC (S2MPU08)**: register access, needed for the sensor rail (auto-rotate), likely through ACPM like the CPU clocks
* **Display**: the DECON frame-done interrupt for real vblank timestamps, panel power-off; later a full
  DECON/DSI/panel driver
* **Charging**: higher current limits for wall chargers; a kernel charger driver instead of the userspace watchdog kicker
* **Audio**, haptics, sensors, power off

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
