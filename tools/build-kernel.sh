#!/bin/sh
# Build the A40 kernel and pack ~/a40-gentoo/boot.img
set -e
CROSS=${CROSS:-aarch64-unknown-linux-gnu-}
cd ~/a40-gentoo/kernel/linux-samsung-a30-*/
# Old 4.4 host tools don't build as C23 (GCC 15+ default)
HOSTCFLAGS="-O2 -std=gnu89 -fcommon -w"
objcopy -I binary -O ihex firmware/exynos7885_acpm_fvp.fw firmware/exynos7885_acpm_fvp.fw.ihex
make O=out ARCH=arm64 CROSS_COMPILE=$CROSS HOSTCC=gcc HOSTCFLAGS="$HOSTCFLAGS" olddefconfig
make O=out ARCH=arm64 CROSS_COMPILE=$CROSS HOSTCC=gcc HOSTCFLAGS="$HOSTCFLAGS" \
	KBUILD_BUILD_VERSION=1-gentoo KCFLAGS="-Wno-error" -k -j"$(nproc)" Image 2>&1 | tee ~/a40-gentoo/kernel/build.log | grep -E "error|Error|^  (LD|OBJCOPY)" | tail -40
python3 -I ~/a40-gentoo/tools/mkcpio.py ~/a40-gentoo/initramfs/init ~/a40-gentoo/initramfs/initramfs.cpio
python3 -I ~/a40-gentoo/tools/mkboot.py out/arch/arm64/boot/Image ~/a40-gentoo/boot.img --ramdisk ~/a40-gentoo/initramfs/initramfs.cpio
