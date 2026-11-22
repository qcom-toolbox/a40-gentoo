# Let Onboard see focused text fields
export QT_LINUX_ACCESSIBILITY_ALWAYS_ON=1
export QT_ACCESSIBILITY=1
export GTK_MODULES="${GTK_MODULES:+$GTK_MODULES:}gail:atk-bridge"
