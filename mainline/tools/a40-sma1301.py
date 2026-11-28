#!/usr/bin/env python3
# Silicon Mitus SMA1301 speaker amp on the Galaxy A40 (i2c_3 = 13860000, addr 0x1e).
# Register setup follows Samsung's sound/soc/codecs/sma1301.c (sma1301_reset,
# sma1301_setup_pll for a 1.536 MHz BCLK, sma1301_startup), I2S slave, mono.
# Volume register 0x0A is inverted: 0x00 = +23.5 dB ... 0xA7 = -60 dB (0.5 dB steps).
# Usage: a40-sma1301.py on [vol] | vol <v> | off | dump
import fcntl, glob, os, sys

def bus():
    for p in glob.glob("/sys/bus/i2c/devices/i2c-*"):
        if "13860000" in os.path.realpath(p + "/.."):
            return int(p.rsplit("-", 1)[1])
    raise SystemExit("i2c 13860000 not found")

fd = os.open("/dev/i2c-%d" % bus(), os.O_RDWR)
fcntl.ioctl(fd, 0x0706, 0x1e)            # I2C_SLAVE_FORCE
def rd(r):
    os.write(fd, bytes([r])); return os.read(fd, 1)[0]
def wr(r, v): os.write(fd, bytes([r, v & 0xff]))
def upd(r, mask, val): wr(r, (rd(r) & ~mask) | val)

def init(vol):
    rev = rd(0xfa) & 0x38
    es0 = rev <= 0x20
    wr(0x00, 0x80)                       # power off, system clock
    wr(0x0a, vol)
    wr(0x0e, 0xff)                       # slopes fast, muted
    wr(0x10, 0x04)                       # mono
    upd(0x11, 1, 1)                      # mono mix on
    wr(0x14, 0x12)
    for r in (0x2c, 0x2d, 0x2e, 0x2f, 0x30):
        upd(r, 1 << 5, 1 << 5)           # EQ bands bypassed
    wr(0x3b, 0x5a)
    upd(0x3c, 1 << 5, 1 << 5)
    upd(0x3f, (1 << 2) | (1 << 3) | (3 << 5), (1 << 2) | (1 << 3) | (2 << 5))
    wr(0x91, 0x42); wr(0x92, 0x80); wr(0x94, 0x05)
    if es0:
        wr(0x37, 0x38); wr(0x95, 0x21); wr(0x97, 0xa6)
        pll = (0x07, 0xe0, 0x00, 0x00, 0x03)
    else:
        wr(0x37, 0x00); upd(0x3f, 1, 1); wr(0x95, 0x29); wr(0x97, 0x86)
        pll = (0x06, 0xc0, 0x00, 0x00, 0x03)
    wr(0x96, 0xf3)
    upd(0x03, 1 << 4, 0)                 # sample rate converter on
    upd(0x01, 0xf8, 0x00)                # I2S slave, standard I2S, left first
    upd(0xa2, 0x7d, 0x08)                # PLL on, from SCK (BCLK), slave I/O
    for r, v in zip(range(0x8b, 0x90), pll):
        wr(r, v)
    upd(0x8b, 1 << 5, 1 << 5)            # PLL enable
    return rev

def on(vol):
    rev = init(vol)
    upd(0x00, 1, 1)                      # power on
    upd(0x10, 7 << 2, 1 << 2)            # speaker mode mono
    upd(0x0e, 1, 0)                      # unmute
    print("SMA1301 rev %#x on, volume %#x (%.1f dB)" % (rev, vol, -60 + 0.5 * (167 - vol)))

def off():
    upd(0x0e, 1, 1); upd(0x00, 1, 0)
    print("SMA1301 muted and powered off")

cmd = sys.argv[1] if len(sys.argv) > 1 else "dump"
if cmd == "on":
    on(int(sys.argv[2], 0) if len(sys.argv) > 2 else 0x90)
elif cmd == "vol":
    v = int(sys.argv[2], 0); wr(0x0a, v); print("volume %#x (%.1f dB)" % (v, -60 + 0.5 * (167 - v)))
elif cmd == "off":
    off()
else:
    print(" ".join("%02x:%02x" % (r, rd(r)) for r in (0x00, 0x01, 0x03, 0x0a, 0x0e, 0x10, 0x8b, 0xa2, 0xfa, 0xfb)))
