#!/bin/sh
# Install A40 mainline NFC daemon, CLI, OpenRC service, and QML app on the phone.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

install -m 755 "$here/a40-nfcd" /usr/local/bin/a40-nfcd
ln -sf /usr/local/bin/a40-nfcd /usr/local/bin/a40-nfc
install -d /usr/local/share/a40-nfc
install -m 644 "$here/app/main.qml" /usr/local/share/a40-nfc/main.qml
install -m 644 "$here/rootfs/usr/share/applications/a40-nfc.desktop" \
	/usr/share/applications/a40-nfc.desktop
install -m 755 "$here/rootfs/etc/init.d/a40-nfcd" /etc/init.d/a40-nfcd

rc-update add a40-nfcd default >/dev/null 2>&1 || true
rc-service a40-nfcd restart
