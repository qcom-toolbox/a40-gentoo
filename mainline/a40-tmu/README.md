# a40_tmu: CPU/GPU temperature and throttling

Out-of-tree module for the running kernel (no DT change). S-Boot/APM leave the
Exynos 7885 TMUs running; the module only reads them, as Samsung's `exynos_tmu.c`
does for this SoC:

| Block | Base | Zone |
|---|---|---|
| CPU (BIG/LITTLE, probe 0) | 0x10070000 | `cpu-thermal` |
| GPU (G3D, probe 0) | 0x10074000 | `gpu-thermal` |

- TRIMINFO (0x00): bit 23 calibration type, bits 8:0 err1 (25 °C point), bits 17:9
  err2 (85 °C point). This phone: one-point trim, CPU err1 318, GPU err1 314.
- CURRENT_TEMP1_0 (0x40) bits 8:0: T = code - err1 + 25 (two-point: scaled between
  the 25 and 85 °C points).

`cpu-thermal` polls every 1 s (250 ms when passive), step_wise governor:
passive trips at 76 °C (stock BIG zone's first step) and 86 °C, each bound to the
cpufreq cooling devices of both clusters (policy0 A53, policy6 A73); critical at
110 °C (stock "hot" is 115 °C) = orderly shutdown. `gpu-thermal` (every 2 s) only
monitors, with the same critical trip (Panfrost has no devfreq here).

Checked with `emul_temp`: 90 °C put both cooling devices at state 1 (A53
1690 -> 1586 MHz, A73 2184 -> 2080 MHz); back to normal after clearing it. Idle
readings ~41 °C CPU, ~39 °C GPU.

Build (VM) and install:

    make ARCH=arm64 LOCALVERSION=+ -C /root/linux M=$PWD KBUILD_MODPOST_WARN=1 modules
    cp a40_tmu.ko /lib/modules/$(uname -r)/extra/ && depmod

It is loaded from `/etc/local.d/a40-cpufreq.start` (after `a40_cpufreq`, whose
policies it needs). The battery zone comes from the fuel gauge module
(`../s2mu106-fg`), with the temperature supplied by `../charger/a40-charger`.
