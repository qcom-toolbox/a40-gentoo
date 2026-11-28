# Copyright 2026 Gentoo Authors
# Distributed under the terms of the GNU General Public License v2

# Local ebuild for the Galaxy A40 Gentoo port: Plasma Mobile's touch terminal,
# not packaged in ::gentoo. Deps follow its CMakeLists.txt.

EAPI=8

KDE_ORG_CATEGORY="plasma-mobile"
KFMIN=6.0.0
QTMIN=6.5.2
inherit ecm gear.kde.org xdg

DESCRIPTION="Terminal application for Plasma Mobile"
HOMEPAGE="https://apps.kde.org/qmlkonsole/"

LICENSE="GPL-2+ GPL-3+ LGPL-2+"
SLOT="0"
KEYWORDS="~arm64"
IUSE=""

RDEPEND="
	>=dev-libs/kirigami-addons-0.6:6
	>=dev-qt/qt5compat-${QTMIN}:6
	>=dev-qt/qtbase-${QTMIN}:6[gui,widgets]
	>=dev-qt/qtdeclarative-${QTMIN}:6
	>=dev-qt/qtsvg-${QTMIN}:6
	>=kde-frameworks/kconfig-${KFMIN}:6
	>=kde-frameworks/kcoreaddons-${KFMIN}:6
	>=kde-frameworks/ki18n-${KFMIN}:6
	>=kde-frameworks/kirigami-${KFMIN}:6
	>=kde-frameworks/kpty-${KFMIN}:6
	>=kde-frameworks/kwindowsystem-${KFMIN}:6
"
DEPEND="${RDEPEND}"
