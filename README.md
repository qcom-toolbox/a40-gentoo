# Gentoo Linux on the Samsung Galaxy A40 (native, no Android)

Gentoo arm64 (OpenRC, merged-usr, profile `default/linux/arm64/23.0/desktop/plasma`)
running natively on a Galaxy A40 (Exynos 7904), with KDE Plasma (X11 session on fbdev),
touchscreen, Wi-Fi, an on-screen keyboard, and USB networking to a PC.

> [!NOTE]
> This `mainline` branch also has work in progress on a **mainline Linux 7.4** kernel
> (touchscreen, KDE, USB networking/SSH and Wi-Fi work): see [`mainline/`](mainline/README.md).

## What works

- Boot straight into Gentoo from the boot partition (custom kernel + tiny initramfs)
- KDE Plasma 6 X11 session on the framebuffer, SDDM auto-login, 2x scaling
- Touchscreen (`sec_touchscreen` via libinput)
- Wi-Fi (Samsung SCSC `scsc_wlbt`, NetworkManager)
- USB networking (NCM gadget, phone `172.16.42.1`, PC `172.16.42.2`) + SSH (keys only)
- Restart / Shut Down from the Plasma menu (elogind on cgroup v1)
- Onboard on-screen keyboard (phone layout, flat theme), taskbar toggle button

## Known limitations

- Kernel is Samsung's downstream 4.4.177 (no DRM/KMS, so no Wayland / Plasma Mobile, no GPU acceleration)
- Onboard does not pop up automatically yet: needs `dev-qt/qtbase[accessibility]` rebuilt from source
- "Sleep" untested; battery/charging under Linux untested
- Load average sits around 8 because of stuck Samsung kernel threads (not real CPU use)

## Layout

| Path | What |
|---|---|
| `tools/build-kernel.sh` | Cross-builds the kernel (crossdev `aarch64-unknown-linux-gnu`), makes initramfs + `boot.img` |
| `tools/mkboot.py` | Writes an Android v1 boot image with the A40 offsets/board name |
| `tools/mkcpio.py` | Writes the newc initramfs |
| `tools/pc-build.sh` | Builds heavy packages on the PC in a QEMU aarch64 chroot (binpkgs) |
| `tools/onboard-phone-ansi.py` | Adds ANSI Shift/Enter ids to Onboard's Phone layout |
| `initramfs/init.c` | Freestanding init: mounts `/dev/mmcblk0p32`, switch_root to Gentoo (works around the bootloader's `root=`) |
| `diag/diaginit.c` | Early-boot diagnostic init used during bring-up |
| `kernel/patches/` | postmarketOS `linux-samsung-a40` patches + `keep-first-root.patch` |
| `kernel/a40-local-changes.patch` | Local changes: panic handler (log + normal restart), reboot mode cleared on plain reboot |
| `kernel/a40.config` | Kernel `.config` used |
| `rootfs/` | Config files installed on the phone (`*.a40` files are snippets to merge into the stock file) |

Kernel source: `gitlab.com/faveoled/linux-samsung-a30` @ `5eeafe2bfcb93847b403fd92bd92f9d0a9f6341d`.

## Key fixes for this old kernel

- `sys-apps/systemd-utils` masked to 255 (newer udev handles no devices on 4.4), `virtual/libudev-251`
- `rc_cgroup_mode="legacy"` + named `openrc`/`elogind` cgroup hierarchies so elogind starts
- udev rule tagging `fb0` as `master-of-seat` so SDDM gets a graphical seat
- File capabilities broken on this kernel: Portage `bashrc` skips `fcaps`
- Wi-Fi firmware in `/lib/firmware/postmarketos/mx140/` plus `conf/wlan/mac.txt`
- `QT_QUICK_BACKEND=software` instead of llvmpipe for usable UI speed

## Partitions

- boot: `mmcblk0p15`, userdata (Gentoo root, ext4 label `gentoo`): `mmcblk0p32`

Secrets (SSH keys, passwords, Wi-Fi credentials) and Samsung stock images are intentionally not in this repo.

## License

Unless a file says otherwise, everything in this repository is licensed under the
**GNU General Public License, version 2 only** (`GPL-2.0-only`); see [`LICENSE`](LICENSE).
The kernel modules are derived from Linux and from Samsung's GPL kernel sources, so they
must stay under GPL-2.0.

Third-party parts keep their own licenses and copyright holders:

- `mainline/scsc/`: Samsung SCSC Wi-Fi/Bluetooth driver, from Samsung's GPL-2.0 kernel
  release (see [`mainline/scsc/COPYING`](mainline/scsc/COPYING)), with local changes
- `kernel/patches/`: patches from postmarketOS's `linux-samsung-a40` package
- `rootfs/var/db/repos/a40/`: Gentoo ebuild overlay; patches inside it carry their
  upstream authors and licenses

## Disclaimer

This is an unofficial hobby project. It is not affiliated with, endorsed by or supported
by Samsung Electronics, Google, the Gentoo Foundation, KDE e.V. or postmarketOS.
Samsung, Galaxy and Exynos are trademarks of Samsung Electronics Co., Ltd.; all other
trademarks belong to their owners and are used only to name the hardware and software.

No Samsung firmware, proprietary blobs or stock images are distributed here. Firmware
needed at run time (for example Wi-Fi) must be taken from your own device or from
its official sources.

Flashing a custom kernel, writing to hardware registers and the other steps described
here can **brick your phone, damage the battery or hardware, void your warranty and
erase your data**. Everything is provided **as is, without any warranty**, as stated in
sections 11 and 12 of the GPL. You use it entirely at your own risk.
