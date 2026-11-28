# Copyright 2026 Gentoo Authors
# Distributed under the terms of the GNU General Public License v2

# Local ebuild for the Galaxy A40 Gentoo port: Plasma Mobile is not packaged
# in ::gentoo or ::kde. Dependencies follow plasma-mobile 6.7.6 CMakeLists.txt.

EAPI=8

ECM_TEST="forceoptional"
KFMIN=6.26.0
QTMIN=6.10.0
inherit ecm plasma.kde.org

DESCRIPTION="Plasma shell and components for phones and tablets"
HOMEPAGE="https://plasma-mobile.org/ https://invent.kde.org/plasma/plasma-mobile"

LICENSE="GPL-2+ LGPL-2.1+ CC0-1.0"
SLOT="6"
KEYWORDS="~arm64"
IUSE=""

DEPEND="
	>=dev-libs/kirigami-addons-1.0:6
	dev-libs/qcoro[dbus,qml]
	dev-libs/wayland
	>=dev-qt/qtbase-${QTMIN}:6[dbus,gui,network,wayland]
	>=dev-qt/qtdeclarative-${QTMIN}:6
	>=dev-qt/qtsensors-${QTMIN}:6
	>=dev-qt/qtwayland-${QTMIN}:6
	>=kde-frameworks/kauth-${KFMIN}:6
	>=kde-frameworks/kcmutils-${KFMIN}:6
	>=kde-frameworks/kconfig-${KFMIN}:6
	>=kde-frameworks/kdbusaddons-${KFMIN}:6
	>=kde-frameworks/kglobalaccel-${KFMIN}:6
	>=kde-frameworks/ki18n-${KFMIN}:6
	>=kde-frameworks/kio-${KFMIN}:6
	>=kde-frameworks/kitemmodels-${KFMIN}:6
	>=kde-frameworks/kjobwidgets-${KFMIN}:6
	>=kde-frameworks/knotifications-${KFMIN}:6
	>=kde-frameworks/kpackage-${KFMIN}:6
	>=kde-frameworks/kservice-${KFMIN}:6
	>=kde-frameworks/kwindowsystem-${KFMIN}:6
	>=kde-frameworks/modemmanager-qt-${KFMIN}:6
	>=kde-frameworks/networkmanager-qt-${KFMIN}:6
	>=kde-plasma/kpipewire-${KDE_CATV}:6
	>=kde-plasma/kwayland-${KDE_CATV}:6
	>=kde-plasma/kwin-${KDE_CATV}:6
	>=kde-plasma/layer-shell-qt-${KDE_CATV}:6
	>=kde-plasma/libkscreen-${KDE_CATV}:6
	>=kde-plasma/libplasma-${KDE_CATV}:6
	>=kde-plasma/plasma-activities-${KDE_CATV}:6
	>=kde-plasma/plasma-workspace-${KDE_CATV}:6
	media-libs/libepoxy
	virtual/libudev:=
	x11-libs/libxcb
"
RDEPEND="${DEPEND}
	>=kde-plasma/plasma-nano-${KDE_CATV}:6
	>=kde-plasma/plasma-keyboard-${KDE_CATV}:6
	>=kde-plasma/plasma-nm-${KDE_CATV}:6
	>=kde-plasma/plasma-pa-${KDE_CATV}:6
"
BDEPEND="
	>=dev-libs/plasma-wayland-protocols-1.8
	dev-util/wayland-scanner
	virtual/pkgconfig
"

src_prepare() {
	ecm_src_prepare
	# 6.7.6: the Waydroid QML plugin calls ecm_add_qml_module without
	# including ECMQmlModule first, so CMake fails at configure
	sed -i "1i include(ECMQmlModule)" components/waydroidintegrationplugin/CMakeLists.txt || die
}
