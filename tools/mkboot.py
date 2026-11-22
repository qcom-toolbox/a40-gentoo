#!/usr/bin/env python3
"""Build an Android boot image (header v1) for the Galaxy A40, mirroring the stock layout.
usage: mkboot.py KERNEL_IMAGE OUT.img [--ramdisk FILE] [--cmdline STR]"""
import argparse, hashlib, struct

p = argparse.ArgumentParser()
p.add_argument('kernel'); p.add_argument('out')
p.add_argument('--ramdisk'); p.add_argument('--cmdline', default='')
a = p.parse_args()

PAGE = 2048
BASE = 0x10000000
KADDR, RADDR, SADDR, TADDR = BASE + 0x8000, BASE + 0x1000000, BASE + 0xf00000, BASE + 0x100
NAME = b'SRPSA16C004KU'      # board name from the stock boot.img
OSVER = 0x16000173           # os_version/patch level from the stock boot.img
HDRV, HDRSIZE = 1, 1648

kernel = open(a.kernel, 'rb').read()
ramdisk = open(a.ramdisk, 'rb').read() if a.ramdisk else b''
cmd = a.cmdline.encode()
assert len(cmd) < 512 + 1024

sha = hashlib.sha1()
for blob in (kernel, ramdisk, b''):           # kernel, ramdisk, second
    sha.update(blob); sha.update(struct.pack('<I', len(blob)))
sha.update(b''); sha.update(struct.pack('<I', 0))   # recovery_dtbo (v1)
ident = sha.digest().ljust(32, b'\0')

hdr = struct.pack('<8s10I16s512s32s1024sIQI',
    b'ANDROID!', len(kernel), KADDR, len(ramdisk), RADDR, 0, SADDR, TADDR, PAGE, HDRV, OSVER,
    NAME.ljust(16, b'\0'), cmd[:512].ljust(512, b'\0'), ident, cmd[512:].ljust(1024, b'\0'),
    0, 0, HDRSIZE)
assert len(hdr) == HDRSIZE

pad = lambda b: b + b'\0' * ((-len(b)) % PAGE)
img = pad(hdr) + pad(kernel) + (pad(ramdisk) if ramdisk else b'')
open(a.out, 'wb').write(img)
print(f'{a.out}: {len(img)} bytes (kernel {len(kernel)}, ramdisk {len(ramdisk)})')
