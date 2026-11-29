#!/usr/bin/env python3
"""Grab one raw frame from the Galaxy A40 rear camera (S5K2P6) on mainline.

No ISP firmware: the frame goes sensor -> MIPI D-PHY -> CSIS1 -> CSIS virtual
channel 0 DMA -> a40_physbuf buffer, as on stock with CONFIG_CSIS_V5_0 and
CONFIG_USE_CSI_DMAOUT_FEATURE. Register offsets and bit fields are read from
Samsung's fimc-is-hw-csi-v5_0.h; the sequence follows csi_stream_on() in
fimc-is-device-csi_v3.c and the sensor tables from fimc-is-cis-2p6-setB.h.

Usage: a40-cam-raw.py <fimc-is-hw-csi-v5_0.h> <fimc-is-cis-2p6-setB.h> <out.raw>
Needs: a40_physbuf.ko loaded, dev-libs/libgpiod[tools], the camera I2C buses.
"""
import fcntl, glob, mmap, os, re, struct, subprocess, sys, time

HDR, SETB, OUT = sys.argv[1:4]
MODE = "sensor_2p6_setfile_B_1152x864_120fps"
WIDTH, HEIGHT = 1152, 864
SETTLE = 30                    # fimc-is-hw-settle-14nm.h, 1352 Mbps -> 1360 -> 30
LANES = 3                      # CSI_DATA_LANES_4
HW_RAW10 = 0x2B
CSIS_BASE, CSIS_DMA_BASE = 0x14410000, 0x14440000      # CSIS1 (csi_ch 1), CSIS DMA common
PHY_ISO, PHY_RST_REG, PHY_RST_BIT = 0x11c80680, 0x14510840, 8   # D-PHY m0s4A

# ---------------------------------------------------------------- header tables
src = open(HDR).read()
def enum_names(enum):
    body = re.search(r"enum %s\s*\{(.*?)\};" % enum, src, re.S).group(1)
    names = [n for n in re.findall(r"^\s*([A-Z0-9_]+)\s*,?", body, re.M) if not n.endswith("_CNT")]
    return [re.sub(r"^CSIS_(DMA_)?[RF]_", "", n) for n in names]
def table(name):
    body = re.search(r"%s\[[A-Z0-9_]+\]\s*=\s*\{(.*?)\n\};" % name, src, re.S).group(1)
    return body
reg_names = enum_names("fimc_is_hw_csi_reg_name")
reg_offs = [int(o, 16) for o in re.findall(r"\{(0x[0-9A-Fa-f]+),\s*\"", table("csi_regs"))]
fld_names = enum_names("fimc_is_hw_csi_reg_field")
flds = [(int(s), int(w)) for s, w in re.findall(r"\{\"[A-Z0-9_]+\",\s*(\d+)\s*,\s*(\d+)", table("csi_fields"))]
dreg_names = enum_names("fimc_is_hw_csi_dma_reg_name")
dreg_offs = [int(o, 16) for o in re.findall(r"\{(0x[0-9A-Fa-f]+),\s*\"", table("csi_dma_regs"))]
dfld_names = enum_names("fimc_is_hw_csi_dma_reg_field")
dflds = [(int(s), int(w)) for s, w in re.findall(r"\{\"[A-Z0-9_]+\",\s*(\d+)\s*,\s*(\d+)", table("csi_dma_fields"))]
assert len(reg_names) == len(reg_offs) and len(fld_names) == len(flds), "header parse"
R = dict(zip(reg_names, reg_offs)); F = dict(zip(fld_names, flds))
DR = dict(zip(dreg_names, dreg_offs)); DF = dict(zip(dfld_names, dflds))
REG = lambda name, idx=0: reg_offs[reg_names.index(name) + idx]

fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
def M(base, size=0x1000):
    off = base & ~0xfff
    return memoryview(mmap.mmap(fd, size, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=off)).cast("I"), base - off
csis, _ = M(CSIS_BASE, 0x2000); cdma, _ = M(CSIS_DMA_BASE)
pmu, piso = M(PHY_ISO); srg, prst = M(PHY_RST_REG)
def rd(m, o): return m[o // 4]
def wr(m, o, v): m[o // 4] = v & 0xffffffff
def setf(v, fld, val):
    s, w = fld; mask = 0xffffffff if w >= 32 else (1 << w) - 1
    return (v & ~(mask << s)) | ((val & mask) << s)
def getf(v, fld):
    s, w = fld; return (v >> s) & ((1 << w) - 1)
def field(off, fname, val, m=csis, fl=F):
    wr(m, off, setf(rd(m, off), fl[fname], val))

# ---------------------------------------------------------------- sensor
def bus_of(addr):
    for p in glob.glob("/sys/bus/i2c/devices/i2c-*"):
        if addr in os.path.realpath(p + "/.."):
            return int(p.rsplit("-", 1)[1])
pm = os.open("/dev/i2c-%d" % bus_of("13920000"), os.O_RDWR); fcntl.ioctl(pm, 0x0706, 0x56)
def pmic_rd(r): os.write(pm, bytes([r])); return os.read(pm, 1)[0]
def ldo(n, on):
    v = pmic_rd(0x02 + n); os.write(pm, bytes([0x02 + n, (v | 0x80) if on else (v & 0x7f)]))
sen = os.open("/dev/i2c-%d" % bus_of("138b0000"), os.O_RDWR); fcntl.ioctl(sen, 0x0706, 0x2d)
def s_wr(reg, val): os.write(sen, struct.pack(">HH", reg, val))
def s_rd(reg): os.write(sen, struct.pack(">H", reg)); return struct.unpack(">H", os.read(sen, 2))[0]
def gpio(chip, settings):
    subprocess.run(["pkill", "-f", "gpioset -z -c %s " % chip])
    subprocess.run(["gpioset", "-z", "-c", chip] + ["%d=%d" % kv for kv in settings.items()], check=True)
pc, _ = M(0x139b0000); GPC0 = 0x1c0; gpc0_orig = rd(pc, GPC0)
def mclk(on): wr(pc, GPC0, setf(rd(pc, GPC0), (8, 4), 2 if on else getf(gpc0_orig, (8, 4))))
def table_regs(name):
    body = re.search(r"%s\[\]\s*=\s*\{(.*?)\};" % name, open(SETB).read(), re.S).group(1)
    v = [int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]+", body)]
    return [(v[i], v[i + 1]) for i in range(0, len(v), 3)]

def sensor_on():
    gpio("gpiochip22", {4: 0}); gpio("gpiochip20", {5: 0})
    ldo(int(os.environ.get("AVDD_LDO", "6")), 1) if os.environ.get("AVDD_LDO", "6") != "0" else None; time.sleep(0.0002); ldo(2, 1); time.sleep(0.0002); ldo(3, 1); time.sleep(0.0005)
    gpio("gpiochip20", {5: 1}); time.sleep(0.007)
    gpio("gpiochip22", {4: 1}); time.sleep(0.0005)
    mclk(True); time.sleep(0.005)
    print("sensor id %#06x" % s_rd(0x0000))
    s_wr(0xFCFC, 0x4000); s_wr(0x6010, 0x0001); time.sleep(0.003)      # soft reset, sensor FW
    for r, v in table_regs("sensor_2p6_setfile_B_Global"): s_wr(r, v)
    for r, v in table_regs(MODE): s_wr(r, v)
    s_wr(0x6028, 0x4000)
def sensor_off():
    try: s_wr(0x0100, 0x0000); time.sleep(0.05)
    except OSError: pass
    mclk(False); time.sleep(0.001)
    gpio("gpiochip22", {4: 0}); time.sleep(0.003); gpio("gpiochip20", {5: 0})
    ldo(3, 0); ldo(2, 0); ldo(6, 0)
    subprocess.run(["pkill", "-f", "gpioset -z -c gpiochip2"])

# ---------------------------------------------------------------- CSIS
def phy(on):
    if on:
        wr(pmu, piso, rd(pmu, piso) | 1)                                 # isolation bypass
        v = rd(srg, prst) & ~(1 << PHY_RST_BIT); wr(srg, prst, v); wr(srg, prst, v | (1 << PHY_RST_BIT))
    else:
        wr(srg, prst, rd(srg, prst) & ~(1 << PHY_RST_BIT)); wr(pmu, piso, rd(pmu, piso) & ~1)

def csis_start(addr):
    field(R["CSIS_CMN_CTRL"], "SW_RESET", 1)
    for _ in range(10):
        time.sleep(0.00001)
        if not getf(rd(csis, R["CSIS_CMN_CTRL"]), F["SW_RESET"]): break
    for vc in range(4):
        field(REG("DMA0_CTRL", vc * 17), "DMA_N_DISABLE", 0); field(REG("DMA0_CTRL", vc * 17), "DMA_N_UPDT_PTR_EN", 0)
    field(R["PHY_CMN_CTRL"], "HSSETTLE", SETTLE); field(R["PHY_CMN_CTRL"], "S_CLKSETTLECTL", 1)
    v = rd(csis, R["CSIS_CMN_CTRL"]); v = setf(v, F["LANE_NUMBER"], LANES); v = setf(v, F["DESKEW_ENABLE"], 0)
    wr(csis, R["CSIS_CMN_CTRL"], v)
    field(R["PHY_CMN_CTRL"], "S_BYTE_CLK_ENABLE", 1)                    # CONFIG_SOC_EXYNOS7885
    field(R["PHY_CMN_CTRL"], "ENABLE_DAT", 0xF)
    field(R["CSIS_CMN_CTRL"], "INTERLEAVE_MODE", 0)                     # CH0 only
    o = REG("ISP_CONFIG_CH0"); v = rd(csis, o)
    for f, x in (("VIRTUAL_CHANNEL", 0), ("DATAFORMAT", HW_RAW10), ("PARALLEL", 0), ("PIXEL_MODE", 1)): v = setf(v, F[f], x)
    wr(csis, o, v)
    o = REG("ISP_RESOL_CH0"); v = setf(setf(rd(csis, o), F["VRESOL"], HEIGHT), F["HRESOL"], WIDTH); wr(csis, o, v)
    field(R["OTF_FORMAT"], "OTF_FORMAT", 0)
    wr(csis, R["CSIS_INT_MSK0"], 0x011FFF1F); wr(csis, R["DMA_INT_MASK"], 0x00F11FF0)
    # CSIS DMA common block (csi_hw_s_dma_common)
    o = DR["COMMON_DMA_ARB_PRI"]; wr(cdma, o, setf(setf(rd(cdma, o), DF["DMA_ARB_PRI_1"], 1), DF["DMA_ARB_PRI_0"], 2))
    field(DR["COMMON_DMA_CTRL"], "IP_PROCESSING", 1, cdma, DF)
    o = DR["COMMON_DMA_SRAM_SPLIT"]; wr(cdma, o, setf(setf(rd(cdma, o), DF["DMA_SRAM1_SPLIT"], 0x140), DF["DMA_SRAM0_SPLIT"], 0x140))
    field(DR["COMMON_DMA_MATRIX"], "DMA_MATRIX", 0, cdma, DF)
    # VC0 DMA (csi_hw_s_config_dma): 2D, normal packing, legacy storage, RAW10
    o = REG("DMA0_FMT"); v = rd(csis, o)
    for f, x in (("DMA_N_DIM", 0), ("DMA_N_PACK12", 0), ("DMA_N_STORAGE_MODE", 0), ("DMA_N_DATAFORMAT", 0)): v = setf(v, F[f], x)
    wr(csis, o, v)
    field(REG("DMA0_RESOL"), "DMA_N_RESOL", WIDTH)
    field(R["DMA_DATA_CTRL"], "DMA_INPUT_PATH", 1)                      # CSIS_REG_DMA_INPUT_PRL
    o = REG("DMA0_CTRL"); wr(csis, o, setf(rd(csis, o), F["DMA_N_UPDT_FRAMEPTR"], 0))
    for i in range(8): wr(csis, REG("DMA0_ADDR1", i), addr)
    o = REG("DMA0_CTRL"); v = setf(rd(csis, o), F["DMA_N_DISABLE"], 1)  # 7885: 1 = enabled
    wr(csis, o, setf(v, F["DMA_N_UPDT_PTR_EN"], 1))
    # csi_hw_enable
    field(R["CSIS_CMN_CTRL"], "UPDATE_SHADOW", 0xF); field(R["CSIS_CMN_CTRL"], "PHY_SEL", 0)
    field(R["PHY_CMN_CTRL"], "ENABLE_CLK", 1); field(R["CSIS_CMN_CTRL"], "CSI_EN", 1)

def csis_stop():
    o = REG("DMA0_CTRL"); wr(csis, o, setf(setf(rd(csis, o), F["DMA_N_DISABLE"], 0), F["DMA_N_UPDT_PTR_EN"], 0))
    field(R["PHY_CMN_CTRL"], "ENABLE_CLK", 0); field(R["PHY_CMN_CTRL"], "ENABLE_DAT", 0)
    field(R["CSIS_CMN_CTRL"], "CSI_EN", 0)

def status(tag):
    names = ["CSIS_INT_SRC0", "CSIS_INT_SRC1", "DMA_INT_SRC", "PHY_CMN_CTRL", "CSIS_CMN_CTRL"]
    print(tag, " ".join("%s=%#010x" % (n, rd(csis, R[n])) for n in names if n in R),
          "DMA0_ACT_CTRL=%#010x" % rd(csis, REG("DMA0_ACT_CTRL")))

addr = int(open("/sys/devices/platform/a40-physbuf/phys").read(), 16)
frame_bytes = WIDTH * HEIGHT * 2          # the VC DMA stores RAW10 unpacked, 16-bit little-endian
buf = open("/sys/devices/platform/a40-physbuf/data", "r+b")
buf.write(b"\xa5" * frame_bytes); buf.flush()                           # marker: unwritten = 0xa5
print("buffer %#x, frame %d bytes; %d regs, %d fields from the header" % (addr, frame_bytes, len(R), len(F)))
try:
    sensor_on()
    phy(True)
    csis_start(addr)
    status("csis armed:")
    # optional overrides, e.g. SET="0x0600=0x0002,0x0204=0x0100" (test pattern, analog gain)
    for kv in filter(None, os.environ.get("SET", "").split(",")):
        r, v = (int(x, 0) for x in kv.split("="))
        s_wr(r, v)
    print("sensor before stream on:", " ".join("%#06x=%#06x" % (r, s_rd(r)) for r in
          (0x0202, 0x0204, 0x020e, 0x0340, 0x0600, 0x0100, 0x0005)))
    s_wr(0x0100, 0x0100)                                                # stream on
    time.sleep(0.02)
    print("sensor streaming: frame count 0x0005=%#06x mode 0x0100=%#06x" % (s_rd(0x0005), s_rd(0x0100)))
    for i in range(10):
        time.sleep(0.05)
        status("t=%3d ms:" % ((i + 1) * 50))
    s_wr(0x0100, 0x0000)
finally:
    csis_stop(); phy(False); sensor_off()
buf.seek(0); data = buf.read(frame_bytes)
open(OUT, "wb").write(data)
untouched = data.count(b"\xa5")
print("frame saved to %s: %d of %d bytes written by the DMA" % (OUT, frame_bytes - untouched, frame_bytes))
