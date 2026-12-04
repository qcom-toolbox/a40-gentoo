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

## Main microphone (on by default, `mic=0` to drop it)

The card has a capture stream for the main mic (PipeWire shows it as the
"Built-in Audio Stereo" source; both channels carry the one mic). Stock record
path: MIC1 -> COD3035X ADC -> I2S (UAIF0, pins gpb0-1..4, codec MCLK gpb0-0)
-> NSRC0 -> SPUM ASRC1 -> SIFM0 -> **WDMA1** (IOVA 0x82000000), driven by the
firmware as input channel 1 (`IPC_PCMCAPTURE`, task and channel id 1, INMUX1
config), as in Samsung's `abox_wdma.c`.

The codec sits on the SPEEDY bus behind the APM and is reached over ACPM
channel 2 with device type **0x03** (DT `cod3035x@03`); see
`../tools/a40-pmic.py` (`codec`). Its power sequences in `cod3035x_seq.h` are
generated from Samsung's `cod3035x.h` by `tools/gen_cod3035x_seq.py` (codec
init, `set_fmt`/`hw_params`, `capture_init`, mic bias, `power_on_mic1`, ADC
unmute, and the reverse). The driver then sets the ADC digital gain to +12 dB
(0x47/0x48 = 0x00); with the +20 dB MIC1 boost, normal speech near the phone
peaks around -10 dBFS.

What was wrong before (2026-12-04):
- The capture used WDMA0. In Samsung's DAPM graph WDMA0 records from RECP
  (RSRC/PIFS), not SIFM0, so nothing ever reached it and UAIF0's mic FIFO
  overflowed (`UAIF0_STATUS` bit 1).
- Codec accesses went to ACPM type 0x07, which is the LassenA analog
  companion (`ACPM_ADDR_CODECA`), not the COD3035X: the codec stayed off and its
  I2S data pin stayed low. Those writes left LassenA registers (0x10-0xf6) at
  COD3035X init values; nothing visible broke.

`/sys/devices/platform/soc@0/14a50000.abox/fwlog` shows the firmware log;
`../tools/a40-caphold.c` holds a capture open (raw S16 stereo) for register
experiments. Do not read the ABOX SysMMU registers past 0x78: that hangs the
bus.

Not done: second/third mics (MIC2/MIC3), headset mic, earpiece, a mixer control
for the mic gain.
