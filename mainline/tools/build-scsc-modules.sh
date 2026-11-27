#!/bin/bash
# Build the Samsung SCSC (mx140) Wi-Fi modules for the A40 mainline kernel and,
# optionally, stage them for the phone.
#
#   LINUX=/path/to/linux   patched kernel tree, already built with out/ (needs
#                          "make O=out modules" once for Module.symvers)
#   CROSS=aarch64-unknown-linux-gnu-
#   STAGE=/tmp/a40-mod     if set: modules_install into $STAGE/usr/lib/modules
#
# Install on the phone (merged-usr: never extract a "lib/" tree onto /, it would
# replace the /lib -> usr/lib symlink):
#   tar -C $STAGE -cf - usr | ssh root@172.16.42.1 'tar -C / -xf - && depmod -a <release>'
set -e
M=$(cd "$(dirname "$0")/.." && pwd)
: "${LINUX:?set LINUX to the built kernel tree}"
CROSS=${CROSS:-aarch64-unknown-linux-gnu-}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
cp -r "$M/scsc/." "$W/"
K=(make -C "$LINUX" O=out ARCH=arm64 CROSS_COMPILE="$CROSS")
[ -f "$LINUX/out/Module.symvers" ] || "${K[@]}" -j"$(nproc)" modules
"${K[@]}" M="$W" -j"$(nproc)" modules
ls -l "$W"/*.ko
if [ -n "$STAGE" ]; then
	"${K[@]}" M="$W" INSTALL_MOD_PATH="$STAGE/usr" INSTALL_MOD_STRIP=1 modules_install
	find "$STAGE" -name '*.ko*'
fi
