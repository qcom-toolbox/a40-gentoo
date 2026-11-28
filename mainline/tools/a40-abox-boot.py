#!/usr/bin/env python3
# Boot Samsung's ABOX firmware (calliope) on the Galaxy A40 from userspace.
# Needs a40_abox_mem.ko loaded (memory + SysMMU page table) and the stock
# calliope_sram.bin / calliope_dram.bin. Follows abox_enable() in Samsung's
# sound/soc/samsung/abox/abox.c. Leaves the speaker amp alone.
import mmap, os, struct, sys, time

FW = sys.argv[1] if len(sys.argv) > 1 else "/root/abox-fw"
DEV = "/sys/bus/platform/devices/14a50000.abox"
fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)

def M(base, size):
    return memoryview(mmap.mmap(fd, size, mmap.MAP_SHARED,
                                mmap.PROT_READ | mmap.PROT_WRITE, offset=base)).cast("I")

sfr = M(0x14a50000, 0x3000)
sram_mm = mmap.mmap(fd, 0x28000, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=0x14b00000)
sram = memoryview(sram_mm).cast("I")
dram_mm = mmap.mmap(fd, 0x400000, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=0xe9400000)
pmu = M(0x11c80000, 0x4000)
mmu = M(0x14a30000, 0x2000)
gicd = M(0x14af1000, 0x1000)
gicc = M(0x14af2000, 0x1000)
cmu = M(0x14800000, 0x8000)

IPC_TX, IPC_RX, TX_ACK, RX_ACK = 0x22000, 0x22300, 0x222fc, 0x225fc
BOOTARGS = 0x22e00
CA7_CFG, CA7_STATUS, CA7_OPT = 0x2520, 0x2524, 0x2528

def rd(m, o): return m[o // 4]
def wr(m, o, v): m[o // 4] = v & 0xffffffff
def upd(m, o, mask, val): wr(m, o, (rd(m, o) & ~mask) | val)
def log(*a): print("%7.3f" % (time.time() - T0), *a, flush=True)
T0 = time.time()

pt = int(open(DEV + "/pt_phys").read(), 16)
log("page table at %#x" % pt)

# 1. CA7 off (wait for it), SysMMU off with faults cleared, remap CA7 address 0 to SRAM
upd(pmu, CA7_OPT, 0x8000, 0)
upd(pmu, CA7_CFG, 1, 0)
for _ in range(1000):
    if not rd(pmu, CA7_STATUS) & 1:
        break
    time.sleep(0.001)
log("CA7 off: status %#x" % rd(pmu, CA7_STATUS))
wr(mmu, 0x0, 0x0)
wr(mmu, 0x64, 0xffffffff)
wr(sfr, 0x10, 0)
wr(sfr, 0x28, 0x14b00000)
# 2. clocks: AUDIF 24.576 MHz (PLL_AUD 1179.648 MHz / 48)
upd(cmu, 0x1800, 0x1ff, 47)
# 3. ABOX GIC: as abox_gic_init_gic() with GIC_IS_SECURE_FREE
wr(gicc, 0x4, 0xff)
wr(gicd, 0x0, 0x3)
for i in range(40):
    wr(gicd, 0x400 + 4 * i, 0x10101010)
# 4. firmware: SRAM (zeroed first) and DRAM, then the boot arguments
sfw = open(FW + "/calliope_sram.bin", "rb").read()
dfw = open(FW + "/calliope_dram.bin", "rb").read()
sram_mm[0:0x28000] = bytes(0x28000)
sram_mm[0:len(sfw)] = sfw
dram_mm[0:0x400000] = bytes(0x400000)
dram_mm[0:len(dfw)] = dfw
args = b"init=ab0x vss=0".ljust(512, b"\0")
sram_mm[BOOTARGS:BOOTARGS + 512] = args
assert sram_mm[0:len(sfw)] == sfw and dram_mm[0:64] == dfw[:64]
log("firmware loaded: sram %d bytes, dram %d bytes" % (len(sfw), len(dfw)))
# 5. SysMMU: page table in both contexts, flush, block, enable
upd(mmu, 0x4, 0, (1 << 20) | (1 << 24))
wr(mmu, 0xc, pt >> 12)
wr(mmu, 0x1020, pt >> 12)
wr(mmu, 0x10, 1)
wr(mmu, 0x10, (1 << 4) | 1)
wr(mmu, 0x0, 0x7)
for _ in range(4096):
    if rd(mmu, 0x8) & 1:
        break
wr(mmu, 0x0, 0x5)
log("SysMMU ctrl %#x cfg %#x status %#x" % (rd(mmu, 0), rd(mmu, 4), rd(mmu, 8)))
# 6. DRAM access on, CA7 power and enable
wr(sfr, 0x10, 1)
upd(pmu, CA7_CFG, 1, 1)
upd(pmu, CA7_OPT, 0x8000, 0x8000)
for _ in range(1000):
    if rd(pmu, CA7_STATUS) & 1:
        break
    time.sleep(0.001)
upd(pmu, 0x3048, 0x10000000, 0x10000000)   # pad retention off
log("CA7 status %#x, PC %#x" % (rd(pmu, CA7_STATUS), rd(sfr, 0x2c3c)))

# 7. listen for messages from the firmware
names = {1: "SYSTEM", 2: "PCMPLAYBACK", 3: "PCMCAPTURE", 4: "OFFLOAD", 5: "ERAP"}
end = time.time() + float(sys.argv[2] if len(sys.argv) > 2 else 3)
seen = 0
while time.time() < end:
    if rd(sram, RX_ACK):
        w = [rd(sram, IPC_RX + 4 * i) for i in range(8)]
        wr(sram, RX_ACK, 0)
        seen += 1
        log("msg ipcid=%d(%s) task=%d type=%#x p1=%#x p2=%#x p3=%#x" %
            (w[0], names.get(w[0], "?"), w[1], w[2], w[3], w[4], w[5]))
        if w[0] == 1 and w[2] == 4 and w[3] == 0xb00d:
            log("boot done (CPU gear request from BOOT)")
    time.sleep(0.0005)
log("%d messages; CA7 PC %#x status %#x" %
    (seen, rd(sfr, 0x2c3c), rd(pmu, CA7_STATUS)))
