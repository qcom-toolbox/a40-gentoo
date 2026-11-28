# a40_abox: Galaxy A40 speaker sound card

ALSA card "Galaxy A40" (one playback PCM, 48 kHz S16 stereo, plus "Speaker
Playback Volume/Switch") for the bottom speaker on mainline Linux.

Playback goes through Samsung's ABOX firmware (calliope) on the ABOX Cortex-A7,
like stock Android: ALSA buffer -> RDMA0 -> SPUS0 -> SIFS1 -> UAIF3 (I2S) ->
Silicon Mitus SMA1301 amp (i2c 13860000, 0x1e). See the comment at the top of
`a40_abox.c` for the memory map and boot sequence.

## Requirements

- The `abox@14a50000`, `&i2c_3` and `aud_spk_bus` nodes from
  `../kernel/exynos7885-a40.dts`.
- ALSA built as modules (`CONFIG_SOUND=m CONFIG_SND=m CONFIG_SND_PCM=m
  CONFIG_SND_TIMER=m`); the kernel used here has sound disabled, so they are
  built out of tree from a copy of the kernel tree with those options on.
- Samsung's firmware, from the stock `vendor.img` (`/firmware/` in it), copied
  to the phone. It is not distributed here:

      /lib/firmware/abox/calliope_sram.bin
      /lib/firmware/abox/calliope_dram.bin

- `../rootfs/etc/modprobe.d/a40-abox.conf` (module load order) and
  `media-video/wireplumber`, so PipeWire exposes the card to apps.

## Build

    make ARCH=arm64 LOCALVERSION=+ -C <kernel tree with sound=m> M=$PWD KBUILD_MODPOST_WARN=1 modules

The module binds by compatible `samsung,a40-abox` and autoloads at boot. The
firmware is booted when the PCM is first opened (and again after suspend).
The amp's hardware volume is capped at -11.5 dB.
