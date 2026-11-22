#!/usr/bin/env python3
"""Write a minimal newc cpio initramfs: dirs, /dev/console, and /init from a file.
usage: mkcpio.py INIT_BINARY OUT.cpio"""
import sys, time
init = open(sys.argv[1], 'rb').read()
ino = [300000]
def ent(name, mode, data=b'', rdev=(0, 0), nlink=1):
    ino[0] += 1
    n = name.encode() + b'\0'
    h = b'070701' + b''.join(b'%08X' % v for v in (
        ino[0], mode, 0, 0, nlink, int(time.time()), len(data), 0, 0, rdev[0], rdev[1], len(n), 0))
    out = h + n
    out += b'\0' * ((-len(out)) % 4)
    out += data + b'\0' * ((-len(data)) % 4)
    return out
cpio = b''
for d in ('dev', 'proc', 'sys', 'newroot', 'root'):
    cpio += ent(d, 0o040755, nlink=2)
cpio += ent('dev/console', 0o020600, rdev=(5, 1))
cpio += ent('init', 0o100755, init)
cpio += ent('TRAILER!!!', 0)
cpio += b'\0' * ((-len(cpio)) % 512)
open(sys.argv[2], 'wb').write(cpio)
print(f'{sys.argv[2]}: {len(cpio)} bytes')
