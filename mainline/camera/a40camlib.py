# SPDX-License-Identifier: GPL-2.0
"""Drive the Galaxy A40 cameras from userspace on mainline Linux.

There is no ISP firmware: each frame goes sensor -> MIPI D-PHY -> CSIS ->
CSIS virtual channel 0 DMA -> the a40_physbuf buffer, the path Samsung's
kernel uses with CONFIG_CSIS_V5_0 + CONFIG_USE_CSI_DMAOUT_FEATURE. The DMA
stores RAW10 unpacked as 16-bit little-endian, black level 64, Bayer GRBG.

Register offsets and fields come from a40cam_data.py (generated from Samsung's
GPL sources by gen_a40cam_data.py); the sequence follows csi_stream_on() in
fimc-is-device-csi_v3.c and the sensor drivers' power/stream sequences.

Needs root, a40_physbuf.ko (cached, with mmap and sync), the camera I2C buses
from the A40 device tree and gpioset from dev-libs/libgpiod[tools].
"""
import fcntl, glob, mmap, os, struct, subprocess, time

from a40cam_data import CSI_REG_NAMES, CSI_REG_OFFS, CSI_FIELDS as F, CSI_DMA_REGS as DR, \
    CSI_DMA_FIELDS as DF, SENSOR_TABLES

R = dict(zip(CSI_REG_NAMES, CSI_REG_OFFS))
PHYSBUF = "/sys/devices/platform/a40-physbuf"
PMIC_BUS, PMIC_ADDR = "13920000", 0x56          # S2MPB03 on USI0 (hsi2c_4)
PINCTRL_CAM, GPC0_CON = 0x139b0000, 0x1c0        # MCLK pins gpc0-0..2, function 2
CSIS_DMA_BASE = 0x14440000                       # CSIS DMA common block
HW_RAW10 = 0x2B
I2C_SLAVE = 0x0706
MIN_FPS = 20                                     # AE may slow a mode down to this
GUARD, GUARD_BYTE = 256 * 1024, 0xA5             # guard band after each frame slot
# CSIS_INT_SRC0 errors: SOT_HS[19:16] LOST_FS[15:12] LOST_FE[11:8] OVER WRONG_CFG ECC CRC ID
LINK_ERRORS = 0x000FFF1F
CSIS_BASES = (0x14400000, 0x14410000, 0x14420000, 0x14430000)

# Positions and rails from the stock A40 board overlay (dtbo) and Samsung's
# fimc-is-device-module-*.c; lane rates/settle values from the sensor CFG tables.
CAMERAS = {
    "rear": dict(
        label="Rear", sensor="S5K2P6", i2c="138b0000", addr=0x2d, data_bytes=2,
        ldos=[6, 2, 3],                          # AVDD 2.8, DVDD 1.05, VDDIO 1.8
        af=("gpiochip20", 5), reset=("gpiochip22", 4), mclk=2,
        csis=0x14410000, phy_iso=0x11c80680, phy_rst=8, lanes=4, settle=30, mbps=1352,
        width=1152, height=864, fps=120, rot=90, mirror=0, preview_scale=1, nbuf=4,
        start=[(0xFCFC, 0x4000, 2), (0x6010, 0x0001, 2), (0, 3000, 0)],     # soft reset
        after=[(0x6028, 0x4000, 2)], page=(0xFCFC, 0x4000),
        gain_max=0x200),
    "front": dict(
        label="Front", sensor="S5K2X5", i2c="138a0000", addr=0x10, data_bytes=2,
        ldos=[1, 5, 3],                          # DVDD 1.05, AVDD 2.8, VDDIO 1.8
        af=None, reset=("gpiochip22", 5), mclk=1,
        csis=0x14400000, phy_iso=0x11c8067c, phy_rst=16, lanes=4, settle=46, mbps=2093,
        width=2352, height=1764, fps=30, rot=270, mirror=1, preview_scale=2,
        # one buffer: with two alternating 8.3 MB buffers the phone froze
        # (screen artefacts, then a hang) after ~1 s; one buffer ran cleanly
        nbuf=1,
        start=[], after=[(0x6028, 0x4000, 2)], page=(0xFCFC, 0x4000),
        gain_max=0x200),
    "wide": dict(
        label="Wide", sensor="S5K5E9", i2c="138c0000", addr=0x10, data_bytes=1,
        ldos=[4, 7, 3],                          # DVDD 1.2, AVDD 2.8, VDDIO 1.8
        af=None, reset=("gpiochip21", 5), mclk=0,
        csis=0x14430000, phy_iso=0x11c80678, phy_rst=0, iso_shared=True,  # PMU 0x678 also isolates the DSI (display) PHY
        lanes=2, settle=19, mbps=0,      # mipi speed not given in the CFG
        width=1296, height=972, fps=60, rot=90, mirror=0, preview_scale=1, nbuf=4,
        start=[], after=[], page=None,
        gain_max=0x200),
}


def i2c_bus(ctrl):
    for p in glob.glob("/sys/bus/i2c/devices/i2c-*"):
        if ctrl in os.path.realpath(p + "/.."):
            return int(p.rsplit("-", 1)[1])
    raise OSError("no I2C bus for controller %s" % ctrl)


def setf(v, fld, val):
    s, w = fld
    mask = 0xffffffff if w >= 32 else (1 << w) - 1
    return (v & ~(mask << s)) | ((val & mask) << s)


def getf(v, fld):
    s, w = fld
    return (v >> s) & ((1 << w) - 1)


def stop_all_csis():
    """Disable every CSIS receiver and its VC DMAs (e.g. left running by a killed process)."""
    for base in CSIS_BASES:
        c = Mem(base, 0x2000)
        for vc in range(4):
            o = CSI_REG_OFFS[CSI_REG_NAMES.index("DMA0_CTRL") + vc * 17]
            c.wr(o, setf(setf(c.rd(o), F["DMA_N_DISABLE"], 0), F["DMA_N_UPDT_PTR_EN"], 0))
        c.field(R["CSIS_CMN_CTRL"], F["CSI_EN"], 0)
    time.sleep(0.05)                                         # let a frame in flight finish


class Mem:
    """A 32-bit register window through /dev/mem."""
    _fd = None

    def __init__(self, base, size=0x1000):
        if Mem._fd is None:
            Mem._fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
        off = base & ~0xfff
        self.map = mmap.mmap(Mem._fd, size + (base - off), mmap.MAP_SHARED,
                             mmap.PROT_READ | mmap.PROT_WRITE, offset=off)
        self.m, self.o = memoryview(self.map).cast("I"), base - off

    def rd(self, off):
        return self.m[(self.o + off) // 4]

    def wr(self, off, v):
        self.m[(self.o + off) // 4] = v & 0xffffffff

    def field(self, off, fld, val):
        self.wr(off, setf(self.rd(off), fld, val))


class I2CDev:
    def __init__(self, ctrl, addr):
        self.fd = os.open("/dev/i2c-%d" % i2c_bus(ctrl), os.O_RDWR)
        fcntl.ioctl(self.fd, I2C_SLAVE, addr)

    def close(self):
        os.close(self.fd)


class PMIC(I2CDev):
    def __init__(self):
        super().__init__(PMIC_BUS, PMIC_ADDR)

    def rd(self, r):
        os.write(self.fd, bytes([r]))
        return os.read(self.fd, 1)[0]

    def ldo(self, n, on):
        v = self.rd(0x02 + n)
        os.write(self.fd, bytes([0x02 + n, (v | 0x80) if on else (v & 0x7f)]))


class Sensor(I2CDev):
    """16-bit register addresses; data is 8 or 16 bits wide per write."""

    def wr(self, reg, val, nbytes=2):
        if nbytes == 0:
            time.sleep(val / 1e6)
        elif nbytes == 1:
            os.write(self.fd, struct.pack(">HB", reg, val))
        else:
            os.write(self.fd, struct.pack(">HH", reg, val))

    def rd16(self, reg):
        os.write(self.fd, struct.pack(">H", reg))
        return struct.unpack(">H", os.read(self.fd, 2))[0]

    def write_table(self, rows):
        for reg, val, nbytes in rows:
            self.wr(reg, val, nbytes)


_gpio_procs = {}


def gpio(chip, line, value):
    """Hold a GPIO line with a gpioset process (libgpiod v2 releases lines on exit)."""
    key = (chip, line)
    old = _gpio_procs.pop(key, None)
    if old:
        old.terminate()
        old.wait()
    if value is not None:
        _gpio_procs[key] = subprocess.Popen(["gpioset", "-c", chip, "%d=%d" % (line, value)],
                                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(0.01)


class PhysBuf:
    def __init__(self, size):
        cur = 0
        if os.path.exists(PHYSBUF + "/data"):
            cur = os.path.getsize(PHYSBUF + "/data")
        if cur < size or not os.path.exists(PHYSBUF + "/sync"):
            subprocess.run(["rmmod", "a40_physbuf"], stderr=subprocess.DEVNULL)
            subprocess.run(["modprobe", "a40_physbuf", "size_kb=%d" % ((size + 1023) // 1024)], check=True)
        self.phys = int(open(PHYSBUF + "/phys").read(), 16)
        self.size = os.path.getsize(PHYSBUF + "/data")
        self.fd = os.open(PHYSBUF + "/data", os.O_RDWR)
        self.map = mmap.mmap(self.fd, self.size)
        self.syncf = os.open(PHYSBUF + "/sync", os.O_WRONLY)

    def read(self, off, n):
        os.write(self.syncf, b"cpu %d %d" % (off, n))
        return self.map[off:off + n]

    def fill(self, off, n, byte):
        self.map[off:off + n] = bytes([byte]) * n
        os.write(self.syncf, b"dev %d %d" % (off, n))

    def close(self):
        self.map.close()
        os.close(self.fd)
        os.close(self.syncf)


class Camera:
    def __init__(self, name):
        self.name, self.p = name, CAMERAS[name]
        p = self.p
        self.w, self.h = p["width"], p["height"]
        self.frame_bytes = self.w * self.h * 2
        # each frame slot is followed by a guard band filled with GUARD_BYTE;
        # if the DMA ever writes into it, the camera is stopped (see check_guards)
        self.stride = (self.frame_bytes + GUARD + 0xfff) & ~0xfff
        self.pmic = PMIC()
        self.sen = Sensor(p["i2c"], p["addr"])
        self.csis = Mem(p["csis"], 0x2000)
        self.cdma = Mem(CSIS_DMA_BASE)
        self.pmu = Mem(p["phy_iso"])
        self.sysreg = Mem(0x14510840)
        self.pinctrl = Mem(PINCTRL_CAM)
        self._mclk_off = getf(self.pinctrl.rd(GPC0_CON), (4 * p["mclk"], 4))
        if self._mclk_off == 2:
            self._mclk_off = 0                                  # left on by a crashed run: input
        self.buf = None
        self.streaming = False
        self.frame_length = 0
        self.exposure, self.gain = 0, 0x20

    # ------------------------------------------------------------ power
    def _mclk(self, on):
        fld = (4 * self.p["mclk"], 4)
        self.pinctrl.field(GPC0_CON, fld, 2 if on else self._mclk_off)

    def power_on(self):
        p = self.p
        subprocess.run(["pkill", "-f", "gpioset -z -c gpiochip2"])   # lines held by a40-cam-raw.py
        gpio(*p["reset"], 0)
        if p["af"]:
            gpio(*p["af"], 0)
        for n in p["ldos"]:
            self.pmic.ldo(n, 1)
            time.sleep(0.0005)
        if p["af"]:
            gpio(*p["af"], 1)
            time.sleep(0.007)
        gpio(*p["reset"], 1)
        time.sleep(0.001)
        self._mclk(True)
        time.sleep(0.006)

    def power_off(self):
        p = self.p
        try:
            self.stream(False)
        except OSError:
            pass
        self._mclk(False)
        time.sleep(0.001)
        gpio(*p["reset"], 0)
        time.sleep(0.002)
        for n in reversed(p["ldos"]):
            self.pmic.ldo(n, 0)
        gpio(*p["reset"], None)
        if p["af"]:
            gpio(*p["af"], None)

    def sensor_id(self):
        if self.p["page"]:
            self.sen.wr(*self.p["page"])
        return self.sen.rd16(0x0000)

    def init_sensor(self):
        global_tab, mode_tab = SENSOR_TABLES[self.name]
        self.sen.write_table(self.p["start"])
        self.sen.write_table(global_tab)
        self.sen.write_table(mode_tab)
        self.sen.write_table(self.p["after"])
        if self.p["page"]:
            self.sen.wr(*self.p["page"])
        self.frame_length = self.base_frame_length = self.sen.rd16(0x0340)
        # longest frame AE may use: the mode's rate slowed down to MIN_FPS at most
        self.max_frame_length = max(self.base_frame_length,
                                    int(self.base_frame_length * self.p["fps"] / MIN_FPS))
        self.exposure = min(self.frame_length - 8, max(16, self.frame_length // 2))
        self.set_exposure(self.exposure, self.gain)

    def set_exposure(self, lines, gain):
        """Coarse integration time (lines) and analog gain (0x20 = 1x).

        The frame is lengthened (lower frame rate, down to MIN_FPS) when the
        exposure needs more lines than the mode's frame has.
        """
        lines = max(4, min(int(lines), self.max_frame_length - 8))
        self.frame_length = max(self.base_frame_length, lines + 8)
        self.exposure = lines
        self.gain = max(0x20, min(int(gain), self.p["gain_max"]))
        s, b = self.sen, self.p["data_bytes"]
        regs = ((0x0340, self.frame_length), (0x0202, self.exposure), (0x0204, self.gain))
        if self.p["page"]:
            s.wr(*self.p["page"])
        if b == 1:
            s.wr(0x0104, 1, 1)                              # grouped parameter hold
            for reg, v in regs:
                s.wr(reg, v >> 8, 1)
                s.wr(reg + 1, v & 0xff, 1)
            s.wr(0x0104, 0, 1)
        else:
            s.wr(0x0104, 0x0100)
            for reg, v in regs:
                s.wr(reg, v)
            s.wr(0x0104, 0x0000)

    def stream(self, on):
        if self.p["page"]:
            self.sen.wr(*self.p["page"])
        if self.p["data_bytes"] == 1:
            self.sen.wr(0x0100, 1 if on else 0, 1)
        else:
            self.sen.wr(0x0100, 0x0100 if on else 0)
        self.streaming = on

    # ------------------------------------------------------------ MIPI / CSIS
    def _phy(self, on):
        iso, bit = self.p["phy_iso"], 1 << self.p["phy_rst"]
        if on:
            self.pmu.wr(0, self.pmu.rd(0) | 1)                  # isolation bypass
            v = self.sysreg.rd(0) & ~bit
            self.sysreg.wr(0, v)
            self.sysreg.wr(0, v | bit)
        else:
            self.sysreg.wr(0, self.sysreg.rd(0) & ~bit)
            if not self.p.get("iso_shared"):
                self.pmu.wr(0, self.pmu.rd(0) & ~1)

    def _reg(self, name, idx=0):
        return CSI_REG_OFFS[CSI_REG_NAMES.index(name) + idx]

    def csis_start(self):
        c, d, p = self.csis, self.cdma, self.p
        n = p["nbuf"]                                           # 8 DMA slots; slot i -> buffer i % n
        stop_all_csis()
        self.buf = PhysBuf(self.stride * n)
        for i in range(n):
            self.buf.fill(i * self.stride, self.frame_bytes, 0)
            self.buf.fill(i * self.stride + self.frame_bytes, self.stride - self.frame_bytes, GUARD_BYTE)
        self._phy(True)
        c.field(R["CSIS_CMN_CTRL"], F["SW_RESET"], 1)
        for _ in range(10):
            time.sleep(0.00001)
            if not getf(c.rd(R["CSIS_CMN_CTRL"]), F["SW_RESET"]):
                break
        for vc in range(4):
            o = self._reg("DMA0_CTRL", vc * 17)
            c.wr(o, setf(setf(c.rd(o), F["DMA_N_DISABLE"], 0), F["DMA_N_UPDT_PTR_EN"], 0))
        c.field(R["PHY_CMN_CTRL"], F["HSSETTLE"], p["settle"])
        c.field(R["PHY_CMN_CTRL"], F["S_CLKSETTLECTL"], 1)
        deskew = p["mbps"] > 1500
        if deskew:
            # csi_hw_s_lane(), CONFIG_SOC_EXYNOS7885 (14 nm D-PHY): above 1.5 Gbps
            # the slave PHY needs skew calibration: S_DPHYCTL[33] enable,
            # [39:34] max code 0x24, [63:60] compare-run time 3
            o = R["PHY_SCTRL_1"]
            c.wr(o, (c.rd(o) & ~0xF00000FE) | (1 << 1) | (0x24 << 2) | (0x3 << 28))
        v = setf(c.rd(R["CSIS_CMN_CTRL"]), F["LANE_NUMBER"], p["lanes"] - 1)
        c.wr(R["CSIS_CMN_CTRL"], setf(v, F["DESKEW_ENABLE"], int(deskew)))
        c.field(R["PHY_CMN_CTRL"], F["S_BYTE_CLK_ENABLE"], 1)          # CONFIG_SOC_EXYNOS7885
        c.field(R["PHY_CMN_CTRL"], F["ENABLE_DAT"], (1 << p["lanes"]) - 1)
        c.field(R["CSIS_CMN_CTRL"], F["INTERLEAVE_MODE"], 0)            # CH0 only
        o = self._reg("ISP_CONFIG_CH0")
        v = c.rd(o)
        for f, x in (("VIRTUAL_CHANNEL", 0), ("DATAFORMAT", HW_RAW10), ("PARALLEL", 0), ("PIXEL_MODE", 1)):
            v = setf(v, F[f], x)
        c.wr(o, v)
        o = self._reg("ISP_RESOL_CH0")
        c.wr(o, setf(setf(c.rd(o), F["VRESOL"], self.h), F["HRESOL"], self.w))
        c.field(R["OTF_FORMAT"], F["OTF_FORMAT"], 0)
        c.wr(R["CSIS_INT_MSK0"], 0x011FFF1F)
        c.wr(R["DMA_INT_MASK"], 0x00F11FF0)
        # CSIS DMA common block (csi_hw_s_dma_common)
        o = DR["COMMON_DMA_ARB_PRI"]
        d.wr(o, setf(setf(d.rd(o), DF["DMA_ARB_PRI_1"], 1), DF["DMA_ARB_PRI_0"], 2))
        d.field(DR["COMMON_DMA_CTRL"], DF["IP_PROCESSING"], 1)
        o = DR["COMMON_DMA_SRAM_SPLIT"]
        d.wr(o, setf(setf(d.rd(o), DF["DMA_SRAM1_SPLIT"], 0x140), DF["DMA_SRAM0_SPLIT"], 0x140))
        d.field(DR["COMMON_DMA_MATRIX"], DF["DMA_MATRIX"], 0)
        # VC0 DMA: 2D, normal packing, legacy storage, RAW10
        o = self._reg("DMA0_FMT")
        v = c.rd(o)
        for f in ("DMA_N_DIM", "DMA_N_PACK12", "DMA_N_STORAGE_MODE", "DMA_N_DATAFORMAT"):
            v = setf(v, F[f], 0)
        c.wr(o, v)
        c.field(self._reg("DMA0_RESOL"), F["DMA_N_RESOL"], self.w)
        c.field(R["DMA_DATA_CTRL"], F["DMA_INPUT_PATH"], 1)
        o = self._reg("DMA0_CTRL")
        c.wr(o, setf(c.rd(o), F["DMA_N_UPDT_FRAMEPTR"], 0))
        for i in range(8):
            c.wr(self._reg("DMA0_ADDR1", i), self.buf.phys + (i % n) * self.stride)
        # the DMA stays off until the link has been seen to run cleanly (dma_on)
        c.field(R["CSIS_CMN_CTRL"], F["UPDATE_SHADOW"], 0xF)
        c.field(R["CSIS_CMN_CTRL"], F["PHY_SEL"], 0)
        c.field(R["PHY_CMN_CTRL"], F["ENABLE_CLK"], 1)
        c.field(R["CSIS_CMN_CTRL"], F["CSI_EN"], 1)

    def dma_on(self):
        c, o = self.csis, self._reg("DMA0_CTRL")
        v = setf(c.rd(o), F["DMA_N_DISABLE"], 1)                # 7885: 1 = enabled
        c.wr(o, setf(v, F["DMA_N_UPDT_PTR_EN"], 1))

    def link_errors(self):
        """MIPI/CSIS error bits seen since the last call (and clear them).

        A garbled link makes the receiver lose frame/line boundaries, and the
        DMA then writes past its buffer (this froze the phone with the front
        camera before deskew was enabled), so any error stops the camera.
        """
        o = R["CSIS_INT_SRC0"]
        v = self.csis.rd(o)
        self.csis.wr(o, v)                                      # write-1-to-clear
        return v & LINK_ERRORS

    def check_guards(self):
        """Raise if the DMA wrote past the end of any frame slot."""
        for i in range(self.p["nbuf"]):
            g = self.buf.read(i * self.stride + self.frame_bytes, self.stride - self.frame_bytes)
            if g.count(GUARD_BYTE) != len(g):
                bad = next(j for j, b in enumerate(g) if b != GUARD_BYTE)
                raise RuntimeError("%s: DMA wrote past frame %d (first stray byte at +%d)" % (self.name, i, bad))

    def csis_stop(self):
        c = self.csis
        o = self._reg("DMA0_CTRL")
        c.wr(o, setf(setf(c.rd(o), F["DMA_N_DISABLE"], 0), F["DMA_N_UPDT_PTR_EN"], 0))
        c.field(R["PHY_CMN_CTRL"], F["ENABLE_CLK"], 0)
        c.field(R["PHY_CMN_CTRL"], F["ENABLE_DAT"], 0)
        c.field(R["CSIS_CMN_CTRL"], F["CSI_EN"], 0)
        self._phy(False)
        if self.buf:
            self.buf.close()
            self.buf = None

    def frame_ptr(self):
        return getf(self.csis.rd(self._reg("DMA0_ACT_CTRL")), F["ACTIVE_DMA_N_FRAMEPTR"])

    def frame_count(self):
        return self.csis.rd(R["FRM_CNT_CH0"])

    def status(self):
        names = ["CSIS_INT_SRC0", "CSIS_INT_SRC1", "DMA_INT_SRC", "PHY_CMN_CTRL", "CSIS_CMN_CTRL", "FRM_CNT_CH0"]
        return " ".join("%s=%#x" % (n, self.csis.rd(R[n])) for n in names if n in R) + \
            " DMA0_ACT_CTRL=%#x" % self.csis.rd(self._reg("DMA0_ACT_CTRL"))

    # ------------------------------------------------------------ whole camera
    def start(self):
        self.power_on()
        try:
            sid = self.sensor_id()
            self.init_sensor()
            self.csis_start()
            self.stream(True)
            time.sleep(0.25)                                    # settle, then judge the link
            self.link_errors()
            time.sleep(0.2)
            err = self.link_errors()
            if err:
                raise RuntimeError("%s: MIPI link errors %#x (%s); DMA left off" % (self.name, err, self.status()))
            self.dma_on()
        except Exception:
            self.stop()
            raise
        return sid

    def stop(self):
        try:
            self.csis_stop()
        finally:
            self.power_off()

    def latest_frame(self):
        """The most recently completed frame (raw bytes), from the ring buffer.

        ACTIVE_DMA_N_FRAMEPTR is the slot the DMA is writing now, so slot - 1
        is the newest complete frame. It stays intact until the DMA comes back
        to its buffer nbuf - 1 frames later; if the pointer moved that far
        while copying, copy again.
        """
        n = self.p["nbuf"]
        if n == 1:
            # every DMA slot is this buffer, so the read may mix two frames
            # (tearing on motion); take it as it is
            return self.buf.read(0, self.frame_bytes)
        for _ in range(4):
            p = self.frame_ptr()
            data = self.buf.read(((p - 1) % 8 % n) * self.stride, self.frame_bytes)
            if (self.frame_ptr() - p) % 8 < n - 1:
                return data
        return data

    def close(self):
        self.pmic.close()
        self.sen.close()
