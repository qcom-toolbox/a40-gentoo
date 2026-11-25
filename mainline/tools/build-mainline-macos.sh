#!/bin/bash
# Build the Galaxy A40 mainline boot.img (uniLoader + Linux + initramfs).
# Tested on macOS (Apple Silicon) with Homebrew llvm, lld, make, gnu-sed,
# coreutils, findutils, gnu-tar, gawk. On Linux the macOS shims are skipped.
#
#   LINUX=/path/to/linux      kernel tree with kernel/0001-*.patch applied
#                             (on macOS it must sit on a case-sensitive volume)
#   UNILOADER=/path/to/uniLoader   https://github.com/ivoszbg/uniLoader
#   INIT_MODE=gentoo|diag     gentoo (default): set the MUIC USB switch, then
#                             boot Gentoo from userdata with initramfs/init.c
#                             diag: dump logs to userdata:/a40-mainline, reboot to TWRP
#   OUT=boot-mainline.img
set -e
M=$(cd "$(dirname "$0")/.." && pwd)	# mainline/
R=$(cd "$M/.." && pwd)			# repo root
: "${LINUX:?set LINUX to the patched kernel tree}"
: "${UNILOADER:?set UNILOADER to a uniLoader checkout}"
OUT=${OUT:-$PWD/boot-mainline.img}
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT

HOSTFLAGS=""
if [ "$(uname)" = Darwin ]; then
	. "$M/tools/env-macos.sh"
	HOSTFLAGS="-D_UUID_T -D__GETHOSTUUID_H -I$M/tools/macos-hostinc -include $M/tools/macos-hostinc/macos-compat.h"
fi
export ARCH=arm64 LLVM=1

CC_INIT="clang --target=aarch64-linux-gnu -ffreestanding -nostdlib -static -fno-stack-protector -fno-builtin -O2 -fuse-ld=lld -Wall"
if [ "${INIT_MODE:-gentoo}" = gentoo ]; then
	$CC_INIT -o "$W/init" "$M/initramfs/muic-usb-init.c"
	$CC_INIT -o "$W/init.gentoo" "$R/initramfs/init.c"
	{ sed "s#/Volumes/a40build/init#$W/init#" "$M/initramfs/initramfs.list"
	  echo "file /init.gentoo $W/init.gentoo 0755 0 0"; } > "$W/initramfs.list"
else
	$CC_INIT -o "$W/init" "$M/initramfs/diag-mainline.c"
	sed "s#/Volumes/a40build/init#$W/init#" "$M/initramfs/initramfs.list" > "$W/initramfs.list"
fi

cd "$LINUX"
mkdir -p out
[ -f out/.config ] || cp "$M/kernel/a40-mainline.config" out/.config
scripts/kconfig/merge_config.sh -m -O out out/.config "$M/kernel/a40-mainline.fragment" >/dev/null
sed -i "s#^CONFIG_INITRAMFS_SOURCE=.*#CONFIG_INITRAMFS_SOURCE=\"$W/initramfs.list\"#" out/.config
make O=out olddefconfig HOSTCFLAGS="$HOSTFLAGS"
make O=out -j"$(getconf _NPROCESSORS_ONLN)" HOSTCFLAGS="$HOSTFLAGS" Image exynos/exynos7885-a40.dtb

# uniLoader is used unmodified with its Galaxy A30 config (same SoC, panel
# size and framebuffer address as the A40)
cd "$UNILOADER"
cp "$LINUX/out/arch/arm64/boot/Image" blob/Image
cp "$LINUX/out/arch/arm64/boot/dts/exynos/exynos7885-a40.dtb" blob/dtb
cp "$LINUX/out/usr/initramfs_data.cpio" blob/ramdisk
(unset ARCH; make ARCH=aarch64 LLVM=1 a30_defconfig && make ARCH=aarch64 LLVM=1 -j8)
python3 -I "$R/tools/mkboot.py" uniLoader "$OUT" --ramdisk "$LINUX/out/usr/initramfs_data.cpio"
