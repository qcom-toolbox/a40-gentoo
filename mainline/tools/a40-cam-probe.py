#!/usr/bin/env python3
# Power the A40 rear main camera (S5K2P6) the way Samsung's module code does,
# read its ID over I2C, then power it down again.
import fcntl, glob, mmap, os, subprocess, time

def bus_of(addr):
    for p in glob.glob("/sys/bus/i2c/devices/i2c-*"):
        if addr in os.path.realpath(p + "/.."):
            return int(p.rsplit("-", 1)[1])
PMIC_BUS, SENSOR_BUS = bus_of("13920000"), bus_of("138b0000")
pm = os.open("/dev/i2c-%d" % PMIC_BUS, os.O_RDWR); fcntl.ioctl(pm, 0x0706, 0x56)
def pmic_rd(r): os.write(pm, bytes([r])); return os.read(pm, 1)[0]
def pmic_wr(r, v): os.write(pm, bytes([r, v]))
def ldo(n, on):
    r = 0x02 + n; v = pmic_rd(r)
    pmic_wr(r, (v | 0x80) if on else (v & ~0x80))
def gpio(chip, settings):
    subprocess.run(["pkill", "-f", "gpioset -z -c %s " % chip])
    subprocess.run(["gpioset", "-z", "-c", chip] + ["%d=%d" % kv for kv in settings.items()], check=True)

fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
pc = memoryview(mmap.mmap(fd, 0x1000, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=0x139b0000)).cast("I")
GPC0_CON = 0x1c0 // 4
con0 = pc[GPC0_CON]
def mclk(on):
    pc[GPC0_CON] = (pc[GPC0_CON] & ~(0xf << 8)) | ((2 if on else (con0 >> 8) & 0xf) << 8)

def sensor_read16(reg):
    s = os.open("/dev/i2c-%d" % SENSOR_BUS, os.O_RDWR)
    try:
        fcntl.ioctl(s, 0x0706, 0x2d)
        os.write(s, bytes([reg >> 8, reg & 0xff]))
        return int.from_bytes(os.read(s, 2), "big")
    finally:
        os.close(s)

print("PMIC bus i2c-%d, sensor bus i2c-%d; LDO regs before:" % (PMIC_BUS, SENSOR_BUS),
      " ".join("%02x" % pmic_rd(r) for r in range(3, 10)))
try:
    gpio("gpiochip22", {4: 0}); gpio("gpiochip20", {5: 0})     # reset low, AF off
    ldo(6, 1); time.sleep(0.0002)                               # RCAM1_AVDD_2P8
    ldo(2, 1); time.sleep(0.0002)                               # RCAM1_DVDD_1P05
    ldo(3, 1); time.sleep(0.0005)                               # CAM_VDDIO_1P8
    gpio("gpiochip20", {5: 1}); time.sleep(0.007)               # AF 2.8 V enable
    gpio("gpiochip22", {4: 1}); time.sleep(0.0005)              # reset high
    mclk(True); time.sleep(0.005)                               # 26 MHz MCLK out
    print("powered: LDO regs", " ".join("%02x" % pmic_rd(r) for r in range(3, 10)))
    for reg in (0x0000, 0x0002, 0x0004):
        try:
            print("sensor reg %#06x = %#06x" % (reg, sensor_read16(reg)))
        except OSError as e:
            print("sensor reg %#06x: %s" % (reg, e))
finally:
    mclk(False); time.sleep(0.001)
    gpio("gpiochip22", {4: 0}); time.sleep(0.003)
    gpio("gpiochip20", {5: 0})
    ldo(3, 0); ldo(2, 0); ldo(6, 0)
    subprocess.run(["pkill", "-f", "gpioset -z -c gpiochip2"])
    print("powered down: LDO regs", " ".join("%02x" % pmic_rd(r) for r in range(3, 10)))
