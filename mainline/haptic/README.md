# A40 vibration motor (mainline)

The coin (ERM) motor is driven by the haptic block of the S2MU106 (I2C 0x3A on the
S2MU106 bus, 13840000.i2c) in the stock "ERM_GPIO" mode: the motor runs while
**gpp0-3** is high.

**The missing piece:** S-Boot leaves the haptic block's amplitude coefficient
**AMPCOEF1 (0x19) at 0x7f**, and with that the motor does not move. Samsung's
`s2mu106_haptic` driver writes **0x74** at init. Found by dumping the haptic
registers under TWRP (Samsung 4.4 kernel) while it vibrated: they never change
while buzzing, and AMPCOEF1 was the only difference from mainline.
HAPTIC_MODE (0x09) is already 0x41 (ERM_HDPWM) from S-Boot.

## Pieces

- `a40-haptic.c` (+ `rootfs/etc/init.d/a40-haptic`): sets AMPCOEF1, holds gpp0-3,
  and creates the uinput force-feedback device **"a40-vibrator"** (FF_RUMBLE,
  FF_PERIODIC, FF_CONSTANT, FF_GAIN). An effect switches the motor on for its
  length times its repeat count (capped at 10 s). There is no intensity
  control: the motor is on or off.
- `rootfs/etc/udev/rules.d/70-a40-vibrator.rules`: `FEEDBACKD_TYPE=vibra` and
  `uaccess`, so feedbackd and the desktop user can drive it.
- `a40-vibrate.c`: `a40-vibrate MS` buzzes through the FF API (a test, and handy
  in scripts).
- feedbackd (GURU, `~arm64`: feedbackd, feedbackd-device-themes, gmobile) gives
  Plasma Mobile's haptics (`org.sigxcpu.Feedback.Haptic`) a backend.

Pulses closer than ~0.5 s apart blur together: the motor needs a moment to spin
down.

## Install (on the phone, as root)

    sh install.sh
    cp rootfs/etc/portage/package.accept_keywords/a40-feedbackd /etc/portage/package.accept_keywords/
    emerge dev-libs/feedbackd
    glib-compile-schemas /usr/share/glib-2.0/schemas/

feedbackd aborts at start ("Settings schema 'org.sigxcpu.feedbackd' is not
installed") until the GSettings schemas are compiled; the ebuild did not do it
here. Tested: `fbcli -E button-pressed` and the `org.sigxcpu.Feedback.Haptic.Vibrate`
call Plasma Mobile's haptics plugin makes both vibrate.
