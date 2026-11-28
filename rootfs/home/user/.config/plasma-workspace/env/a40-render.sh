# Rendering setup for the Galaxy A40 (Plasma env script, sourced at login)
if [ "$XDG_SESSION_TYPE" = wayland ] && [ -e /dev/dri/renderD128 ]; then
	# Mainline kernel with Panfrost (Mali-G71): KWin composites with OpenGL.
	# The display is simpledrm (card0), which Mesa does not know, so force its
	# render-only path (kmsro): scan out on card0, render on the Panfrost node.
	# With the a40-decon KMS driver (DRM name "exynos") Mesa picks kmsro by
	# itself for the compositor only; the override is just for simpledrm.
	if ! grep -qs a40-decon /sys/class/drm/card*/device/uevent; then
		export MESA_LOADER_DRIVER_OVERRIDE=exynos
	fi
else
	# No GPU (4.4 kernel, or X11 on fbdev): Qt Quick software renderer
	export QT_QUICK_BACKEND=software
	export QSG_RENDER_LOOP=basic
	if [ "$XDG_SESSION_TYPE" = wayland ]; then
		# KWin must composite on Wayland: use its QPainter (CPU) backend
		export KWIN_COMPOSE=Q
	else
		export KWIN_COMPOSE=N
	fi
fi
