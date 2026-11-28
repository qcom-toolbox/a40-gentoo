#!/usr/bin/env python3
# Start RDMA0 playback through the running ABOX firmware (after a40-abox-boot.py).
# Route: RDMA0 -> SPUS0 -> SIFS1 -> UAIF3 (I2S master, 48 kHz S16 stereo) -> amp.
# The buffer at IOVA 0x81000000 is filled by a40_abox_mem.ko. Does not touch the amp.
# Usage: a40-abox-play.py [seconds] [stop]
import ctypes, mmap, os, struct, sys, time

SECS = float(sys.argv[1]) if len(sys.argv) > 1 else 1.0
fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
def M(base, size):
    return memoryview(mmap.mmap(fd, size, mmap.MAP_SHARED,
                                mmap.PROT_READ | mmap.PROT_WRITE, offset=base)).cast("I")
sfr, sram, gicd, cmu = M(0x14a50000, 0x3000), M(0x14b00000, 0x28000), M(0x14af1000, 0x1000), M(0x14800000, 0x8000)
rd = lambda m, o: m[o // 4]
def wr(m, o, v): m[o // 4] = v & 0xffffffff
def upd(m, o, mask, val): wr(m, o, (rd(m, o) & ~mask) | val)
T0 = time.time()
def log(*a): print("%7.3f" % (time.time() - T0), *a, flush=True)

IPC_TX, IPC_RX, TX_ACK, RX_ACK = 0x22000, 0x22300, 0x222fc, 0x225fc
IPC_SYSTEM, IPC_PCMPLAYBACK = 1, 2
PCM_OPEN, PCM_HW_PARAMS, PCM_PREPARE, PCM_TRIGGER, PCM_SET_BUFFER = 11, 14, 16, 17, 20
RD = 0x1000

def drain():
    while rd(sram, RX_ACK):
        w = [rd(sram, IPC_RX + 4 * i) for i in range(6)]
        wr(sram, RX_ACK, 0)
        log("  <- ipcid=%d task=%d type=%d p=%#x %#x %#x" % tuple(w))

def ipc(words, irq):
    body = struct.pack("<%dI" % len(words), *[w & 0xffffffff for w in words]).ljust(764, b"\0")
    for i in range(0, 764, 4):
        wr(sram, IPC_TX + i, struct.unpack_from("<I", body, i)[0])
    wr(sram, TX_ACK, 1)
    wr(gicd, 0xf00, (1 << 16) | (irq & 0xf))
    for _ in range(2000):
        if not rd(sram, TX_ACK):
            return 0
        time.sleep(0.0005)
        drain()
    return -1

def pcm(msgtype, *params, ch=0):
    r = ipc([IPC_PCMPLAYBACK, ch, msgtype, ch] + list(params), IPC_PCMPLAYBACK)
    log("-> PCM msg %d %s: %s" % (msgtype, params, "ok" if r == 0 else "no ack"))

if len(sys.argv) > 2 and sys.argv[2] == "stop":
    pcm(PCM_TRIGGER, 0)
    upd(sfr, 0x530, 1, 0)
    sys.exit(0)

drain()
r = ipc([IPC_SYSTEM, 0, 2], IPC_SYSTEM)   # ABOX_RESUME
log("-> RESUME:", "ok" if r == 0 else "no ack")

# Linux-side routing and UAIF3, as Samsung's abox.c does
if os.environ.get("R30"): wr(sfr, 0x30, int(os.environ["R30"], 0)); log("reg 0x30 = %#x" % rd(sfr, 0x30))
upd(cmu, 0x1800, 0x1ff, 47)               # AUDIF 24.576 MHz
upd(cmu, 0x1824, 0x1f, 15)                # UAIF3 BCLK 1.536 MHz
upd(cmu, 0x1014, 1, 0)
SIFS = int(os.environ.get("SIFS", "1"))      # 1 = SIFS1 direct, 0 = SIFS0 (mixer)
upd(sfr, 0x40, 0xf << 12, (2 if SIFS == 1 else 1) << 12)  # UAIF SPK3 <- SIFS1 / SIFS0
upd(sfr, 0x200, 0xf, int(os.environ.get("ASRC", "1")) | ((0 if SIFS == 1 else 1) << 1))  # SPUS0: in RDMA, out SIFS1/SIFS0, ASRC
upd(sfr, 0x204, 7 << 16, 0)               # SIFS1 <- SPUS OUT0
wr(sfr, 0x534, 0x0904F000 | (1 << 23))    # UAIF3: I2S, 16-bit, 2 slots, BCLK polarity normal (set while active)
wr(sfr, 0x530, 0x01000004)                # UAIF3: master

# Firmware-side rates and formats (the mixer_paths "ABOX Sampling Rate ..." controls)
IPC_ABOX_CONFIG = 0xA
for name, msg, p1, p2 in (("mixer rate", 1, 48000, 0), ("out1 rate", 2, 48000, 0), ("out2 rate", 3, 48000, 0),
                          ("mixer format", 0x10, 16, 2), ("out1 format", 0x11, 16, 2)):
    r = ipc([IPC_ABOX_CONFIG, 0, msg, p1, p2], IPC_ABOX_CONFIG)
    log("-> config %s: %s" % (name, "ok" if r == 0 else "no ack"))
log("SIFS_CNT0 %#x CNT1 %#x SPUS_CTRL0..3 %s" % (rd(sfr, 0x280), rd(sfr, 0x284),
    [hex(rd(sfr, 0x200 + 4 * i)) for i in range(4)]))

PERIOD, COUNT = 4800 * 4, 10              # 100 ms periods, 1 s ring
SNAP = lambda: [rd(sfr, o) for o in range(0, 0x700, 4)] + [rd(sfr, 0x1000 + o) for o in range(0, 0x40, 4)]
before = SNAP()
pcm(PCM_OPEN)
pcm(PCM_SET_BUFFER, 0x81000000, PERIOD, COUNT)
pcm(PCM_HW_PARAMS, 48000, 16, 2)
pcm(PCM_PREPARE)
pcm(PCM_TRIGGER, 1)
wr(sfr, RD + 0x20, int(os.environ.get("SB", "0x80"), 0))   # RDMA SRAM bank limit (larger values stall)
upd(sfr, 0x530, 1, 1)                     # UAIF3 speaker output on
log("RDMA0 ctrl0 %#x buf %#x..%#x period %#x" % (rd(sfr, RD), rd(sfr, RD + 8), rd(sfr, RD + 0xc), rd(sfr, RD + 0x10)))

gp = M(0x148f0000, 0x1000)
lv = [0, 0, 0, 0]
for _ in range(20000):
    v = rd(gp, 0x44)
    for b in range(4): lv[b] += (v >> b) & 1
log("gpb2 pins 0-3 high counts out of 20000:", lv, "CON", hex(rd(gp, 0x40)))
after = SNAP()
offs = list(range(0, 0x700, 4)) + [0x1000 + o for o in range(0, 0x40, 4)]
for o, a, b in zip(offs, before, after):
    if a != b: log("  reg %#06x: %#010x -> %#010x" % (o, a, b))
log("  live: ROUTE0 %#x SPUS0 %#x SPUS1 %#x SPUS2 %#x SPUS3 %#x UAIF3 %#x %#x %#x" % (rd(sfr,0x40), rd(sfr,0x200), rd(sfr,0x204), rd(sfr,0x208), rd(sfr,0x20c), rd(sfr,0x530), rd(sfr,0x534), rd(sfr,0x53c)))
AMP = os.environ.get("AMP")       # e.g. AMP=0x90,0x80,0x70: amp volumes, SECS each
if AMP:
    import subprocess
    for v in AMP.split(","):
        subprocess.run(["python3", "/root/a40-sma1301.py", "on" if v == AMP.split(",")[0] else "vol", v])
        t = time.time()
        while time.time() - t < SECS: drain(); time.sleep(0.02)
    subprocess.run(["python3", "/root/a40-sma1301.py", "off"])
end = time.time() + (0 if AMP else SECS)
last = None
while time.time() < end:
    st = rd(sfr, RD + 0x30)
    if st != last:
        log("RDMA0 status %#x (offset %#x)" % (st, (st >> 16) & 0x1fff))
        last = st
    drain()
    time.sleep(0.02)

pcm(PCM_TRIGGER, 0)
upd(sfr, 0x530, 1, 0)
log("stopped; RDMA0 status %#x UAIF3 status %#x" % (rd(sfr, RD + 0x30), rd(sfr, 0x53c)))
