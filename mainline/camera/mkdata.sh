#!/bin/sh
# Regenerate a40cam_data.py. $1 = directory holding Samsung's sources:
# fimc-is-hw-csi-v5_0.h and fimc-is-cis-{2p6-setB,2x5-setA,5e9-setB}.h
# (drivers/media/platform/exynos/fimc-is2 of an Exynos 7885 Samsung kernel).
D=${1:?source directory}
exec python3 -I "$(dirname "$0")/gen_a40cam_data.py" "$D/fimc-is-hw-csi-v5_0.h" "$(dirname "$0")/a40cam_data.py" \
  rear=$D/fimc-is-cis-2p6-setB.h:sensor_2p6_setfile_B_Global:sensor_2p6_setfile_B_1152x864_120fps \
  front=$D/fimc-is-cis-2x5-setA.h:sensor_2x5_setfile_A_Global:sensor_2x5_setfile_A_2352x1764_30fps \
  wide=$D/fimc-is-cis-5e9-setB.h:sensor_5e9_setfile_B_Global:sensor_5e9_setfile_B_1296x972_60fps
