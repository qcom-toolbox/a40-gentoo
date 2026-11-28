# Copyright 2026 Gentoo Authors
# Distributed under the terms of the GNU General Public License v2

# Local ebuild for the Galaxy A40 Gentoo port: Plasma Mobile's Settings app,
# not packaged in ::gentoo or ::kde. Hosts the same KCMs as System Settings
# (including plasma-mobile's kcm_mobileshell, kcm_navigation, ...) in a
# touch-friendly single-column layout. Deps follow its CMakeLists.txt.

EAPI=8

KDE_ORG_CATEGORY="plasma-mobile"
KFMIN=6.26.0
QTMIN=6.10.0
inherit ecm gear.kde.org xdg

DESCRIPTION="Settings application for Plasma Mobile"
HOMEPAGE="https://invent.kde.org/plasma-mobile/plasma-settings"

LICENSE="GPL-2+ LGPL-2.1+ CC0-1.0"
SLOT="0"
KEYWORDS="~arm64"
IUSE=""

RDEPEND="
	dev-libs/kirigami-addons:6
	>=dev-qt/qtbase-${QTMIN}:6[gui,widgets]
	>=dev-qt/qtdeclarative-${QTMIN}:6
	>=kde-frameworks/kcmutils-${KFMIN}:6
	>=kde-frameworks/kcoreaddons-${KFMIN}:6
	>=kde-frameworks/kcrash-${KFMIN}:6
	>=kde-frameworks/kdbusaddons-${KFMIN}:6
	>=kde-frameworks/ki18n-${KFMIN}:6
	>=kde-frameworks/kirigami-${KFMIN}:6
	>=kde-frameworks/kitemmodels-${KFMIN}:6
	>=kde-frameworks/kitemviews-${KFMIN}:6
	>=kde-frameworks/kservice-${KFMIN}:6
"
DEPEND="${RDEPEND}"
