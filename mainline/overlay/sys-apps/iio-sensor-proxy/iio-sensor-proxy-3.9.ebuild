# Copyright 2026 Gentoo Authors
# Distributed under the terms of the GNU General Public License v2

# Local ebuild for the Galaxy A40 Gentoo port: iio-sensor-proxy is no longer
# in ::gentoo. Feeds the accelerometer (st_lsm6dsx) to KWin's auto-rotation.

EAPI=8

inherit meson udev

DESCRIPTION="IIO accelerometer, light and proximity sensor to D-Bus proxy"
HOMEPAGE="https://gitlab.freedesktop.org/hadess/iio-sensor-proxy"
SRC_URI="https://gitlab.freedesktop.org/hadess/${PN}/-/archive/${PV}/${P}.tar.bz2"

LICENSE="GPL-3+"
SLOT="0"
KEYWORDS="~arm64"

DEPEND="
	>=dev-libs/glib-2.76:2
	>=dev-libs/libgudev-237
	sys-auth/polkit
"
RDEPEND="${DEPEND}
	sys-apps/dbus
"
BDEPEND="
	dev-util/glib-utils
	virtual/pkgconfig
"

src_configure() {
	local emesonargs=(
		-Dudevrulesdir="$(get_udevdir)"/rules.d
		-Dsystemdsystemunitdir="${EPREFIX}"/usr/lib/systemd/system
		-Dssc-support=disabled
		-Dtests=false
		-Dgtk-tests=false
		-Dgtk_doc=false
	)
	meson_src_configure
}

src_install() {
	meson_src_install
	newinitd "${FILESDIR}"/iio-sensor-proxy.initd iio-sensor-proxy
}

pkg_postinst() {
	udev_reload
	elog "On OpenRC: rc-update add iio-sensor-proxy default"
}
