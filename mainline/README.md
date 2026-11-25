# Mainline Linux on the Galaxy A40 (work in progress)

Gentoo + KDE Plasma booting on a **mainline Linux 7.4** kernel instead of
Samsung's 4.4.177, on the same rootfs (userdata, `mmcblk0p32`).

> [!WARNING]
> Experimental. USB networking and Wi-Fi do **not** work on this kernel yet, so
> once Gentoo is up there is no SSH. Keep TWRP on the recovery partition and a
> copy of your working 4.4 `boot.img` to flash back.

## What works

| | Status |
|---|---|
| Boot | S-Boot → [uniLoader](https://github.com/ivoszbg/uniLoader) (unmodified, `a30_defconfig`) → Linux 7.4, initramfs → Gentoo/OpenRC |
| CPU / RAM | 8 cores (PSCI), 3.77 GB |
| eMMC | HS200, ext4 root read-write |
| Display | `simpledrm` on the framebuffer S-Boot leaves at `0xec000000`; Xorg fbdev + KDE |
| Touchscreen | Zinitix ZT7548 with mainline `zinitix` driver (`zinitix,bt548`), via libinput |
| Buttons | Volume up/down, power (`gpio-keys`) |
| Reboot | `reboot`, `reboot recovery` (TWRP), `reboot download` via PMU INFORM3 |
| Crash logs | ramoops at `0xbd800000`, soft-lockup / hung-task panic |

## What does not work yet

- **USB gadget (NCM/SSH)**: DWC3, the PHY and the configfs gadget come up and the
  S2MU106 reports a sink attach, but the link never sees SOFs from the host.
  See [Bring-up notes](#bring-up-notes).
- **Wi-Fi / Bluetooth**: Samsung SCSC (`scsc_wlbt`, "Maxwell") has no mainline
  driver; not realistic to port in the short term.
- **Power off**: no PMIC power-off driver; elogind's default `HandlePowerKey=poweroff`
  leaves the phone hung, so do not press power in KDE.
- Battery / charging, audio, sensors, modem, camera, GPU (no DECON/DSI driver,
  display is the bootloader framebuffer only), sleep.

## Layout

| Path | What |
|---|---|
| `kernel/0001-ARM64-Samsung-Galaxy-A40-mainline-support.patch` | All kernel changes (below), against torvalds/linux `4dce97c6c` (7.4-rc4) |
| `kernel/exynos7885-a40.dts` | The A40 device tree (also in the patch) |
| `kernel/a40-mainline.fragment` | Config fragment on top of `arm64 defconfig` |
| `kernel/a40-mainline.config` | Full `.config` used |
| `initramfs/muic-usb-init.c` | First-stage `/init`: routes D+/D- to the SoC through the S2MU106 MUIC, then runs `/init.gentoo` (the repo's `initramfs/init.c`) |
| `initramfs/diag-mainline.c` | Alternative `/init` for bring-up: dumps dmesg and hardware info to `userdata:/a40-mainline/`, reboots to TWRP |
| `initramfs/a40-peek.c`, `tools/i2cdump.c` | Tiny static tools to read MMIO via `/dev/mem` and I2C registers |
| `tools/build-mainline-macos.sh` | Builds `boot-mainline.img` (also works on Linux) |
| `tools/env-macos.sh`, `tools/macos-hostinc/` | GNU tools PATH and host-header shims to build the kernel on macOS |
| `rootfs/etc/local.d/a40-mainline-log.start` | Mainline-only logger: dmesg, heartbeat, touch events, DECON/GPIO state to `/var/log/a40-mainline/` |
| `rootfs/etc/X11/xorg.conf.d/41-a40-touch-mainline.conf` | libinput rule for the mainline touchscreen name |

### Kernel patch contents

- `arch/arm64/boot/dts/exynos/exynos7885-a40.dts`: memory and firmware carve-outs
  from the stock DTB, simple-framebuffer, eMMC, keys, touchscreen and its GPIO
  supply, I2C 0/1/4, USB, ramoops, `syscon-reboot` + `syscon-reboot-mode` (INFORM3).
- `exynos7885.dtsi`: USB DRD (DWC3) and USB PHY nodes.
- `phy-exynos5-usbdrd.c`: `samsung,exynos7885-usbdrd-phy` (PMU offset `0x674`) with a
  UTMI init that follows Samsung's USBCON v3.0 sequence and the A40 HS tuning.
- `drivers/usb/typec/s2mu106.c`: new sink-only Type-C driver for the S2MU106 CC
  block (i2c-0 `0x3c`), leaves the chip as Samsung's driver expects on shutdown.

## Build

On macOS the kernel tree must be on a case-sensitive volume, e.g.:

```sh
hdiutil create -size 14g -type SPARSE -fs "Case-sensitive APFS" -volname a40build build.sparseimage
hdiutil attach build.sparseimage
brew install llvm lld make gnu-sed coreutils findutils gnu-tar gawk dtc
```

```sh
cd /Volumes/a40build
git clone https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git
git -C linux checkout 4dce97c6c
git -C linux apply /path/to/a40-gentoo/mainline/kernel/0001-ARM64-Samsung-Galaxy-A40-mainline-support.patch
git clone https://github.com/ivoszbg/uniLoader.git
cd /path/to/a40-gentoo
LINUX=/Volumes/a40build/linux UNILOADER=/Volumes/a40build/uniLoader \
	mainline/tools/build-mainline-macos.sh
```

## Flash and boot (from TWRP)

```sh
adb push boot-mainline.img /tmp/
adb shell 'dd if=/tmp/boot-mainline.img of=/dev/block/by-name/boot bs=1048576 && sync'
adb reboot
```

Back to TWRP from a hung boot: **Vol− + Power** about 7 s, then **Vol+ + Power**.
Back to 4.4: `dd` your saved 4.4 `boot.img` to `by-name/boot` the same way.

Install the rootfs extras once (from TWRP, userdata is `/data`):

```sh
adb push mainline/rootfs/etc/local.d/a40-mainline-log.start /data/etc/local.d/
adb push mainline/rootfs/etc/X11/xorg.conf.d/41-a40-touch-mainline.conf /data/etc/X11/xorg.conf.d/
adb shell chmod 755 /data/etc/local.d/a40-mainline-log.start
```

## Bring-up notes

- **Reboot mode**: S-Boot reads the mode from PMU `INFORM3` (`0x11c8080c`) with
  `0x1234567x` magics (recovery `0x12345674`, download `0x12345671`), like Exynos 7870,
  not from `SYSIP_DAT0` which Samsung's `exynos-reboot.c` writes.
- **Touchscreen IRQ** must be `IRQ_TYPE_LEVEL_LOW`. With a falling edge (what
  Samsung's driver requests) a missed edge leaves INT low forever: touch stops
  after a few taps with a finger stuck "down", and the session looks frozen.
- **S2MU106** stays powered from the battery across reboots, so its registers
  survive into TWRP and stock kernels. After S-Boot it is already attached as a
  sink (`PLUG_MON2=0x26`) but in low-power mode (`PD_CTRL=0x02`).
- **USB status**: GUSB2PHYCFG now matches the Samsung kernel (`0x40102400`, 8-bit
  UTMI via `phy_type = "utmi"`), the MUIC routes D+/D- to USB exactly as in TWRP
  (`CTRL1=0x12/0x13`, `MANUAL_SW_CTRL=0x24`), yet `DSTS` shows no SOF and the
  link in Suspend/Disconnected while under TWRP it is in U0. The Mac never sees a
  device. Next suspects: PHY analog settings not yet matched, VBUS/BC1.2 detection
  in the S2MU106 MUIC, clocks of the USB PHY (`USB20PHY_CLKCORE` / USB PLL rate).
- Register dumps of the working Samsung kernel (DWC3 regdump, S2MU106 PD and MUIC
  banks) were taken under TWRP with `tools/i2cdump.c` and debugfs.
