# a40_poweroff: Exynos 7904 PS_HOLD power-off

Out-of-tree module for the running mainline `7.4` kernel (no DT change / no
`boot.img` reflash needed).

Exynos 7885/7904 powers the board off by clearing bit 8 (`PS_HOLD` output data)
of `PMU_PS_HOLD_CONTROL` (`0x11c8330c`, `0x5300 -> 0x5200`), the same write
performed by Samsung's `sec_power_off()` and mainline `syscon-poweroff` on
other Exynos SoCs. When `PS_HOLD` goes low, the S2MPU08 PMIC sequences all SoC
power rails off. Before pulling `PS_HOLD` low, the handler polls `gpa1-7`
(Power key, active-low, `0x11cb0064` bit 7) for up to 5 s so a still-held
power button does not immediately wake the PMIC back up.

`mainline/kernel/exynos7885-a40.dts` also adds the equivalent `syscon-poweroff`
node under `&pmu_system_controller` for future kernel/DTB builds.

Build (VM, matching the GCC 8.5 phone kernel's global stack-protector ABI) and
install:

    make ARCH=arm64 LOCALVERSION=+ CONFIG_STACKPROTECTOR_PER_TASK=n \
        -C /root/linux M=$PWD KBUILD_MODPOST_WARN=1 modules
    cp a40_poweroff.ko /lib/modules/$(uname -r)/extra/ && depmod

Loaded at boot via `/etc/conf.d/modules` (`modules_7_4`).
