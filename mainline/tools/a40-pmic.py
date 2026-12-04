#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Read/write the S2MPU08 PMIC (and the COD3035X codec) on the Galaxy A40 via ACPM.

Both sit on the SPEEDY bus, which only the APM (ACPM firmware) drives. Samsung's
kernel reaches them with acpm_mfd.c over ACPM IPC channel 2 (stock DT
"s2mpu08mfd", acpm-ipc-channel = <2>):
  cmd[0] = seq << 16 | type << 8 | reg     type 0x01 = PMIC, 0x03 = COD3035X codec
  (DT cod3035x@03, SPEEDY address 3), 0x07 = LassenA analog companion (CODECA)
  cmd[1] = func | value << 8               func 0 read, 1 write, 2 update (mask << 16)
  reply cmd[1]: data in bits 8-15, return code in bits 24-31 (0 = ok)
The AP writes the channel's rx_* queue and reads replies from tx_* (see a40-acpmq.py).

Usage:
  a40-pmic.py read  [pmic|codec] REG
  a40-pmic.py write [pmic|codec] REG VALUE
  a40-pmic.py ldos              list S2MPU08 LDO1-37 (enable bits 7:6, voltage bits 5:0)
  a40-pmic.py dump  [pmic|codec] FIRST LAST
"""
import mmap, os, sys, time

SRAM, SRAM_SIZE, MBOX = 0x02052000, 0x1b000, 0x11c40000
CH = 2
TYPES = {"pmic": 0x01, "codec": 0x03, "codeca": 0x07}


class ACPM:
    def __init__(self, ch=CH):
        fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
        self.v = memoryview(mmap.mmap(fd, SRAM_SIZE, offset=SRAM)).cast("I")
        self.m = memoryview(mmap.mmap(fd, 0x1000, offset=MBOX)).cast("I")
        self.ch = ch
        b = 0x216c + 0x48 * ch
        w = [self.v[b // 4 + i] for i in range(18)]
        self.rr, self.rf, self.rb, self.tr, self.tf, self.tb, self.ql, self.el = \
            w[4], w[5], w[6], w[10], w[11], w[12], w[13], w[14]
        if self.ql < 2:
            raise SystemExit("channel %d has q_len %d; refusing (q_len 1 channels crashed the APM)" % (ch, self.ql))
        self.seq = (int(time.time() * 1000) % 62) + 1

    def call(self, cmd):
        v, m = self.v, self.m
        self.seq = self.seq % 63 + 1
        f, r = v[self.rf // 4], v[self.rr // 4]
        if (f + 1) % self.ql == r:
            raise OSError("ACPM queue full")
        cmd = list(cmd) + [0] * (4 - len(cmd))
        cmd[0] |= self.seq << 16
        for j, x in enumerate(cmd):
            v[(self.rb + self.el * f) // 4 + j] = x
        v[self.rf // 4] = (f + 1) % self.ql
        m[0x08 // 4] = (1 << self.ch) << 16                    # INTGR0: ring the APM
        t = time.time()
        while v[self.tf // 4] == v[self.tr // 4]:
            if time.time() - t > 0.2:
                raise OSError("ACPM: no reply on channel %d" % self.ch)
        reply = None
        i = v[self.tr // 4]
        while i != v[self.tf // 4]:
            e = [v[(self.tb + self.el * i) // 4 + j] for j in range(4)]
            if (e[0] >> 16) & 0x3f == self.seq:
                reply = e
            i = (i + 1) % self.ql
        v[self.tr // 4] = v[self.tf // 4]
        m[0x20 // 4] = 1 << self.ch                             # clear our interrupt
        if reply is None:
            raise OSError("ACPM: reply with another sequence number")
        return reply

    def read(self, typ, reg):
        r = self.call([typ << 8 | reg, 0])
        if (r[1] >> 24) & 0xff:
            raise OSError("speedy read %#x:%#04x failed (%#x)" % (typ, reg, r[1] >> 24))
        return (r[1] >> 8) & 0xff

    def write(self, typ, reg, val):
        r = self.call([typ << 8 | reg, 1 | (val & 0xff) << 8])
        if (r[1] >> 24) & 0xff:
            raise OSError("speedy write %#x:%#04x failed (%#x)" % (typ, reg, r[1] >> 24))


def ldo_volts(n, vsel):
    # S2MPU08 LDO ranges (s2mpu08-regulator.c); returned as a hint, not authoritative
    return None


def main():
    a = ACPM()
    cmd = sys.argv[1]
    if cmd == "ldos":
        for n in range(1, 38):
            reg = 0x2b + n
            val = a.read(0x01, reg)
            print("LDO%-2d reg %#04x = %#04x  enable %d  vsel %d" % (n, reg, val, val >> 6, val & 0x3f))
        return
    typ = TYPES[sys.argv[2]]
    if cmd == "read":
        print("%#04x" % a.read(typ, int(sys.argv[3], 0)))
    elif cmd == "write":
        a.write(typ, int(sys.argv[3], 0), int(sys.argv[4], 0))
    elif cmd == "dump":
        for reg in range(int(sys.argv[3], 0), int(sys.argv[4], 0) + 1):
            print("%#04x = %#04x" % (reg, a.read(typ, reg)))


if __name__ == "__main__":
    main()
