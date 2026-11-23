# Main Status

- Device: Samsung Galaxy A40 (SM-A405F, Exynos 7904), running Gentoo Linux arm64 natively (no Android) on Samsung's
  downstream 4.4.177 kernel

> [!IMPORTANT]
> **This is an unofficial port.** The status below is from testing on 2026-11-23 and changes often; how each fix
> works is in the [README](README.md), the kernel patches under [`kernel/patches/`](kernel/patches) and the phone
> config under [`rootfs/`](rootfs). Profile `default/linux/arm64/23.0/desktop/plasma`, OpenRC, merged-usr.

✅ works · ⚠️ partly works · ❌ does not work yet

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
| 🧭 Sensors | | ❌ |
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
