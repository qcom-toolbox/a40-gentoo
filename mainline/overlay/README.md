# a40 Portage overlay

Local ebuilds for the Galaxy A40 Gentoo port that are not in `::gentoo` or `::kde`.

| Package | Why |
|---|---|
| `kde-plasma/plasma-mobile-6.7.6` | Plasma Mobile shell. Not packaged in Gentoo; dependencies follow its `CMakeLists.txt`. Patches the 6.7.6 Waydroid QML plugin, which calls `ecm_add_qml_module` without including `ECMQmlModule`. |
| `kde-apps/plasma-settings-26.08.3` | Plasma Mobile's Settings app (single-column, touch layout for the same KCMs). Not in ::gentoo. |
| `sys-apps/iio-sensor-proxy-3.9` | Accelerometer to D-Bus proxy for KWin auto-rotation; no longer in ::gentoo. Adds an OpenRC init script (upstream ships only a systemd unit). |

Install on the phone (or a build chroot):

```sh
cp -r mainline/overlay /var/db/repos/a40
printf '[a40]\nlocation = /var/db/repos/a40\nauto-sync = no\npriority = 60\n' > /etc/portage/repos.conf/a40.conf
mkdir -p /etc/portage/package.accept_keywords
printf 'kde-plasma/plasma-mobile ~arm64\nkde-plasma/plasma-nano **\nkde-apps/plasma-settings ~arm64\nsys-apps/iio-sensor-proxy ~arm64\n' > /etc/portage/package.accept_keywords/a40-plasma-mobile
emerge kde-plasma/plasma-mobile
```

`plasma-nano` 6.7.6 is in `::gentoo` but only keyworded `~amd64`; it is
architecture-independent QML, hence `**`. Plasma Mobile needs the Wayland
session on the mainline kernel with Panfrost (see `../README.md`).
