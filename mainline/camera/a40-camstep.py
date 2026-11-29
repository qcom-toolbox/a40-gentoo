#!/usr/bin/env python3
"""Bring a camera up one step at a time, logging each step to disk (fsync'd)
*before* running it, with pauses in between. After a hang, the log's last line
names the step that froze the phone.

Usage: a40-camstep.py rear|front|wide [log]   (default log /root/camstep-NAME.log)
The DMA is never enabled.
"""
import os, sys, time

sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
import a40camlib

name = sys.argv[1]
logf = open(sys.argv[2] if len(sys.argv) > 2 else "/root/camstep-%s.log" % name, "a")


def log(msg):
    line = "%s %s" % (time.strftime("%H:%M:%S"), msg)
    print(line, flush=True)
    logf.write(line + "\n")
    logf.flush()
    os.fsync(logf.fileno())


def step(msg, fn, pause=3.0):
    log("STEP " + msg)
    r = fn()
    log("  done" + ("" if r is None else ": %r" % (r,)))
    time.sleep(pause)
    return r


log("==== %s step test" % name)
cam = a40camlib.Camera(name)
try:
    step("power on (LDOs, reset, MCLK)", cam.power_on)
    step("read sensor id", lambda: hex(cam.sensor_id()))
    step("write global + mode tables", cam.init_sensor)
    step("sensor stream on, receiver still off", lambda: cam.stream(True), pause=5)
    step("sensor stream off", lambda: cam.stream(False))
    step("D-PHY + CSIS on (no DMA), sensor stopped", cam.csis_start, pause=3)
    step("sensor stream on into CSIS (no DMA)", lambda: cam.stream(True), pause=0.5)
    for i in range(10):
        log("  t=%.1fs link errors %#x %s" % ((i + 1) * 0.5, cam.link_errors(), cam.status()))
        time.sleep(0.5)
finally:
    log("STEP stop and power off")
    cam.stop()
    cam.close()
    log("  done")
