#!/bin/bash
# Build the phone's remaining Gentoo packages on this PC inside a QEMU aarch64 chroot.
# Run as root:  sudo ~/a40-gentoo/tools/pc-build.sh <step>
#   qemu    - add the static aarch64 user-mode emulator to app-emulation/qemu, enable binfmt
#   sync    - copy the phone's root filesystem into $CHROOT (phone must be reachable over USB)
#   build   - build the remaining packages in the chroot as binary packages (all 32 threads)
#   umount  - unmount the chroot's /proc, /sys, /dev
set -euo pipefail

CHROOT=/var/tmp/a40-chroot
U="$(cd "$(dirname "$0")/.." && pwd)"
SSH=(ssh -i "$U/ssh/id_ed25519" -o UserKnownHostsFile="$U/ssh/known_hosts" root@172.16.42.1)
PKGS=(kde-plasma/plasma-meta x11-base/xorg-server x11-drivers/xf86-video-fbdev net-misc/chrony)

[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }

step_qemu() {
	local f=/etc/portage/package.use/qemu
	grep -q "qemu_user_targets_aarch64" "$f" || \
		echo "app-emulation/qemu static-user qemu_user_targets_aarch64" >> "$f"
	echo ">>> $f:"; cat "$f"
	/usr/bin/emerge -1v --autounmask-continue app-emulation/qemu
	rc-update add qemu-binfmt default
	rc-service qemu-binfmt restart
	ls -la /usr/bin/qemu-aarch64
	file /usr/bin/qemu-aarch64
	cat /proc/sys/fs/binfmt_misc/qemu-aarch64
}

mount_chroot() {
	mountpoint -q "$CHROOT/proc" || mount -t proc proc "$CHROOT/proc"
	mountpoint -q "$CHROOT/sys"  || mount --rbind /sys "$CHROOT/sys"
	mountpoint -q "$CHROOT/dev"  || mount --rbind /dev "$CHROOT/dev"
	mountpoint -q "$CHROOT/run"  || mount -t tmpfs tmpfs "$CHROOT/run"
	mountpoint -q "$CHROOT/tmp"  || mount -t tmpfs -o size=8G tmpfs "$CHROOT/tmp"
}

step_umount() {
	for m in tmp run dev sys proc; do
		mountpoint -q "$CHROOT/$m" && umount -R "$CHROOT/$m" || true
	done
	echo "unmounted"
}

step_sync() {
	mkdir -p "$CHROOT"
	step_umount >/dev/null
	echo ">>> copying phone root filesystem to $CHROOT (about 6.5 GB)..."
	"${SSH[@]}" 'tar -C / --one-file-system --numeric-owner --xattrs -cpf - \
		--exclude=./swapfile --exclude=./proc --exclude=./sys --exclude=./dev \
		--exclude=./run --exclude=./tmp --exclude=./var/tmp/portage .' \
		| tar -C "$CHROOT" --numeric-owner --xattrs -xpf -
	mkdir -p "$CHROOT"/{proc,sys,dev,run,tmp}
	chmod 1777 "$CHROOT/tmp"
	cp /usr/bin/qemu-aarch64 "$CHROOT/usr/bin/qemu-aarch64"
	cp -L /etc/resolv.conf "$CHROOT/etc/resolv.conf"
	du -sh "$CHROOT"
}

step_build() {
	mount_chroot
	cp -L /etc/resolv.conf "$CHROOT/etc/resolv.conf"
	# PC-only build settings (not copied back to the phone)
	cat > "$CHROOT/etc/portage/make.conf.pc" <<-'EOF'
	MAKEOPTS="-j32"
	FEATURES="${FEATURES} buildpkg -binpkg-request-signature -pid-sandbox -network-sandbox -ipc-sandbox -mount-sandbox -sandbox -usersandbox"
	EOF
	grep -q make.conf.pc "$CHROOT/etc/portage/make.conf" || \
		echo 'source /etc/portage/make.conf.pc' >> "$CHROOT/etc/portage/make.conf"
	chroot "$CHROOT" /usr/bin/env -i HOME=/root TERM="${TERM:-linux}" PATH=/usr/sbin:/usr/bin:/sbin:/bin \
		/bin/bash -lc "emerge --keep-going --buildpkg -v ${PKGS[*]}; echo EMERGE_EXIT=\$?"
	echo ">>> binary packages built:"
	find "$CHROOT/var/cache/binpkgs" -name '*.gpkg.tar' -newer "$CHROOT/etc/portage/make.conf.pc" | sort
}

case "${1:-}" in
	qemu) step_qemu ;;
	sync) step_sync ;;
	build) step_build ;;
	umount) step_umount ;;
	*) sed -n 2,9p "$0"; exit 1 ;;
esac
