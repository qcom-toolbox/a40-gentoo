# Mainline Linux on the Galaxy A40 (work in progress)

Gentoo + KDE Plasma booting on a **mainline Linux 7.4** kernel instead of
Samsung's 4.4.177, on the same rootfs (userdata, `mmcblk0p32`).

> [!WARNING]
> Experimental. Wi-Fi does **not** work on this kernel; USB networking (NCM) and
> SSH do. Keep TWRP on the recovery partition and a copy of your working 4.4
> `boot.img` to flash back.

## What works

| | Status |
|---|---|
| Boot | S-Boot → [uniLoader](https://github.com/ivoszbg/uniLoader) (unmodified, `a30_defconfig`) → Linux 7.4, initramfs → Gentoo/OpenRC |
| CPU / RAM | 8 cores (PSCI), 3.77 GB |
| eMMC | HS200, ext4 root read-write |
| Display | `simpledrm` on the framebuffer S-Boot leaves at `0xec000000`; Xorg fbdev + KDE |
| Touchscreen | Zinitix ZT7548 with mainline `zinitix` driver (`zinitix,bt548`), via libinput |
| Buttons | Volume up/down, power (`gpio-keys`) |
| USB | DWC3 gadget, USB 2.0 high speed (480 Mbit/s), configfs NCM: `usb0` 172.16.42.1, SSH |
| Reboot | `reboot`, `reboot recovery` (TWRP), `reboot download` via PMU INFORM3 |
| Crash logs | ramoops at `0xbd800000`, soft-lockup / hung-task panic |

## What does not work yet

- **Wi-Fi / Bluetooth**: Samsung SCSC (`scsc_wlbt`, "Maxwell") has no mainline
  driver; not realistic to port in the short term.
- **Power off**: no PMIC power-off driver; elogind's default `HandlePowerKey=poweroff`
  leaves the phone hung, so do not press power in KDE.
- Battery / charging, audio, sensors, modem, camera, GPU (no DECON/DSI driver,
  display is the bootloader framebuffer only), sleep.

## Layout

| Path | What |
|---|---|
| `kernel/0001-ARM64-Samsung-Galaxy-A40-mainline-support.patch` | All kernel changes (below), against torvalds/linux `v7.4-rc4` (also applies to `4dce97c6c`) |
| `kernel/exynos7885-a40.dts` | The A40 device tree (also in the patch) |
| `kernel/a40-mainline.fragment` | Config fragment on top of `arm64 defconfig` |
| `kernel/a40-mainline.config` | Full `.config` used |
| `initramfs/muic-usb-init.c` | First-stage `/init`: routes D+/D- to the SoC through the S2MU106 MUIC, then runs `/init.gentoo` (the repo's `initramfs/init.c`) |
| `initramfs/diag-mainline.c` | Alternative `/init` for bring-up: dumps dmesg and hardware info to `userdata:/a40-mainline/`, reboots to TWRP |
| `initramfs/a40-peek.c`, `tools/i2cdump.c` | Tiny static tools to read MMIO via `/dev/mem` and I2C registers |
| `tools/build-mainline-linux.sh` | Builds `boot-mainline.img` on Linux with a GNU cross toolchain (crossdev `aarch64-unknown-linux-gnu`, GCC 8.5 is enough) |
| `tools/build-mainline-macos.sh` | Builds `boot-mainline.img` on macOS with Homebrew LLVM |
| `tools/env-macos.sh`, `tools/macos-hostinc/` | GNU tools PATH and host-header shims to build the kernel on macOS |
| `rootfs/etc/local.d/a40-mainline-log.start` | Mainline-only logger: dmesg, heartbeat, touch events, DECON/GPIO state to `/var/log/a40-mainline/` |
| `rootfs/etc/X11/xorg.conf.d/41-a40-touch-mainline.conf` | libinput rule for the mainline touchscreen name |

### Kernel patch contents

- `arch/arm64/boot/dts/exynos/exynos7885-a40.dts`: memory and firmware carve-outs
  from the stock DTB, simple-framebuffer, eMMC, keys, touchscreen and its GPIO
  supply, I2C 0/1/4, USB, ramoops, `syscon-reboot` + `syscon-reboot-mode` (INFORM3).
- `exynos7885.dtsi`: USB DRD (DWC3) and USB PHY nodes.
- `phy-exynos5-usbdrd.c`: `samsung,exynos7885-usbdrd-phy` (PMU offset `0x674`) with a
  UTMI init that follows Samsung's USBCON v3.0 sequence and the A40 HS tuning,
  overrides the unused PIPE3 interface, and keeps the PHY controller clocks
  (`20phyctrl`, `30phyctrl_0/1`) on while the PHY is powered.
- A40 DT: `PLL_USB` set to 50 MHz and selected for the USB 2.0 PHY clock core.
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
- **USB gadget** needed three fixes, found by diffing registers against the 4.4
  kernel (with `CONFIG_DEVMEM=y` and `initramfs/a40-peek.c`):
  1. `PLL_USB` is off after S-Boot, so the PHY ref clock was 0 Hz and the PHY
     failed to probe. The DT now sets it to 50 MHz (M=400, P=13, S=4, as
     Samsung's CMUCAL) and selects it in `mout_usb_pll`.
  2. `LINKCTRL` bit 16 (`PIPE3_FORCE_EN`, with `FORCE_RX_ELEC_IDLE` set and
     `FORCE_PHY_STATUS` clear), as Samsung's `phy_exynos_usb_v3p1_pipe_ovrd()`.
     Without it the DWC3 stays in USB2 link state "Disconnected", never pulls
     D+ up, and the PHY line state is SE0: the host sees nothing at all.
     Working value: `LINKCTRL=0x00053ff0` (mainline had `0x00043ff0`).
  3. PHY controller clocks kept enabled while powered, as Samsung does.
- After a mainline boot TWRP may have no USB until you tap **Reboot → Recovery**
  in TWRP once.
- Register dumps of the working Samsung kernel (DWC3 regdump, S2MU106 PD and MUIC
  banks) were taken under TWRP with `tools/i2cdump.c` and debugfs.
