#!/usr/bin/env python3
"""Bring-up test for one A40 camera: power on, stream ~1 s, save the latest frame.

Usage: a40-camtest.py rear|front|wide out.raw
Prints the sensor ID, CSIS status and DMA frame pointers while streaming.
"""
import os, sys, time

sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
import a40camlib

name, out = sys.argv[1], sys.argv[2]
cam = a40camlib.Camera(name)
print("%s (%s): %dx%d, %d lanes" % (name, cam.p["sensor"], cam.w, cam.h, cam.p["lanes"]))
try:
    print("sensor id %#06x" % cam.start())          # refuses to enable the DMA on link errors
    print("frame length %d lines, exposure %d, gain %#x, buffer %#x" %
          (cam.frame_length, cam.exposure, cam.gain, cam.buf.phys))
    for i in range(10):
        time.sleep(0.1)
        err = cam.link_errors()
        cam.check_guards()
        print("t=%4d ms fptr=%d link errors %#x %s" % ((i + 1) * 100, cam.frame_ptr(), err, cam.status()))
        if err:
            raise SystemExit("link errors: stopping")
    data = cam.latest_frame()
finally:
    cam.stop()
    cam.close()
open(out, "wb").write(data)
print("saved %s: %d bytes, %d nonzero" % (out, len(data), len(data) - data.count(0)))
