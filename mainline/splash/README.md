# Gentoo boot splash

The first screen at power-on ("Samsung Galaxy A40 … Powered by android") is
drawn by Samsung's S-Boot from a JPEG built into the signed bootloader
(`sboot.bin`). It ignores `logo.jpg` in the `param` partition, and patching the
bootloader itself would break its signature, so that screen stays.

Instead, uniLoader draws a full-screen "Powered by gentoo" splash right before
it starts the kernel, in place of its text log. It stays up until the kernel
console draws over it.

## Build

1. Get the stock `logo.jpg` (1080x2340) from the phone's `param` partition (a
   ustar archive):

       dd if=/dev/block/by-name/param of=param.img   # mmcblk0p12 on the A40
       tar xf param.img logo.jpg

   and the Gentoo signet, `https://www.gentoo.org/assets/img/logo/gentoo-signet.png`.
2. Make the image. The bottom of the Samsung logo becomes "Powered by gentoo" +
   signet, and the Knox line becomes your text:

       SPLASH_PNG=splash.png python3 make_logo.py logo.jpg gentoo-signet.png /dev/null 95232 5 \
           "Not secured by knox that's not a thing anymore."

3. Encode it for uniLoader (run-length, about 190 KB):

       python3 splash2c.py splash.png <uniLoader>/board/samsung/a40-splash.h

4. Apply `uniloader-a40-gentoo-splash.patch` to uniLoader, set
   `CONFIG_A40_GENTOO_SPLASH=y` next to `CONFIG_SAMSUNG_A30=y`, rebuild uniLoader
   and the boot image as usual.

The splash is not in this repository because it contains Samsung's logo artwork
from the stock firmware.
