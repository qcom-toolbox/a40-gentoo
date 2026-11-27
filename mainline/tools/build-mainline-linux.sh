#!/bin/bash
# Build the Galaxy A40 mainline boot.img (uniLoader + Linux + initramfs) on Linux
# with a GNU cross toolchain (e.g. crossdev aarch64-unknown-linux-gnu).
#
#   LINUX=/path/to/linux      kernel tree with kernel/0001-*.patch applied
#   UNILOADER=/path/to/uniLoader   https://github.com/ivoszbg/uniLoader
#   CROSS=aarch64-unknown-linux-gnu-   toolchain prefix
#   INIT_MODE=gentoo|diag     gentoo (default): set the MUIC USB switch, then boot
#                             Gentoo from userdata; diag: dump logs to
#                             userdata:/a40-mainline, reboot to TWRP
#   OUT=boot-mainline.img
set -e
M=$(cd "$(dirname "$0")/.." && pwd)	# mainline/
R=$(cd "$M/.." && pwd)			# repo root
: "${LINUX:?set LINUX to the patched kernel tree}"
: "${UNILOADER:?set UNILOADER to a uniLoader checkout}"
CROSS=${CROSS:-aarch64-unknown-linux-gnu-}
OUT=${OUT:-$PWD/boot-mainline.img}
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT

CC_INIT="${CROSS}gcc -ffreestanding -nostdlib -static -fno-stack-protector -fno-builtin -fno-pie -no-pie -O2 -Wall -Wl,--build-id=none"
if [ "${INIT_MODE:-gentoo}" = gentoo ]; then
	$CC_INIT -o "$W/init" "$M/initramfs/muic-usb-init.c"
	$CC_INIT -o "$W/init.gentoo" "$R/initramfs/init.c"
	{ sed "s#/Volumes/a40build/init#$W/init#" "$M/initramfs/initramfs.list"
	  echo "file /init.gentoo $W/init.gentoo 0755 0 0"; } > "$W/initramfs.list"
else
	$CC_INIT -o "$W/init" "$M/initramfs/diag-mainline.c"
	sed "s#/Volumes/a40build/init#$W/init#" "$M/initramfs/initramfs.list" > "$W/initramfs.list"
fi

KMAKE=(make -C "$LINUX" O=out ARCH=arm64 CROSS_COMPILE="$CROSS")
mkdir -p "$LINUX/out"
[ -f "$LINUX/out/.config" ] || cp "$M/kernel/a40-mainline.config" "$LINUX/out/.config"
(cd "$LINUX" && ARCH=arm64 scripts/kconfig/merge_config.sh -m -O out out/.config "$M/kernel/a40-mainline.fragment" >/dev/null)
sed -i "s#^CONFIG_INITRAMFS_SOURCE=.*#CONFIG_INITRAMFS_SOURCE=\"$W/initramfs.list\"#" "$LINUX/out/.config"
"${KMAKE[@]}" olddefconfig
"${KMAKE[@]}" -j"$(nproc)" Image exynos/exynos7885-a40.dtb

# uniLoader is used unmodified with its Galaxy A30 config (same SoC, panel
# size and framebuffer address as the A40)
cd "$UNILOADER"
cp "$LINUX/out/arch/arm64/boot/Image" blob/Image
cp "$LINUX/out/arch/arm64/boot/dts/exynos/exynos7885-a40.dtb" blob/dtb
cp "$LINUX/out/usr/initramfs_data.cpio" blob/ramdisk
make ARCH=aarch64 CROSS_COMPILE="$CROSS" a30_defconfig
make ARCH=aarch64 CROSS_COMPILE="$CROSS" -j8
python3 -I "$R/tools/mkboot.py" uniLoader "$OUT" --ramdisk "$LINUX/out/usr/initramfs_data.cpio"
