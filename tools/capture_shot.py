#!/usr/bin/env python3
"""Capture the game viewport the board streams over its console UART.

The firmware dump task (temporary) prints:
    @@SHOT <w> <h> <bytes>
    <base64, one 76-char line per chunk>
    @@END
We reset the board, read the port, and decode the region between the markers.
"""
import base64
import re
import string
import sys
import time

import numpy as np
import serial
from PIL import Image

ALPHA = set(string.ascii_letters + string.digits + "+/=")


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
    out = sys.argv[2] if len(sys.argv) > 2 else "/tmp/viewport.png"
    baud = int(sys.argv[3]) if len(sys.argv) > 3 else 115200
    wait = float(sys.argv[4]) if len(sys.argv) > 4 else 120

    s = serial.Serial(port, baud, timeout=0.5)
    s.reset_input_buffer()
    s.setDTR(False)
    s.setRTS(True)
    time.sleep(0.15)
    s.setRTS(False)

    buf = bytearray()
    t0 = time.time()
    while time.time() - t0 < wait:
        buf += s.read(65536)
        if b"@@END" in buf[-16:]:
            break
    s.close()

    raw_all = bytes(buf)
    open("/tmp/dump.bin", "wb").write(raw_all)
    m = re.search(rb"@@SHOT (\d+) (\d+) (\d+)\r?\n", raw_all)
    if not m:
        print("no header, %d bytes" % len(raw_all))
        return 1
    w, h, n = map(int, m.groups())
    end = raw_all.find(b"@@END", m.end())
    region = raw_all[m.end():end]

    lines = [ln for ln in region.split(b"\n") if ln]
    good = [ln for ln in lines if all(chr(c) in ALPHA for c in ln)]
    print("lines=%d base64=%d len0=%d" % (len(lines), len(good), len(good[0]) if good else 0))
    data = base64.b64decode(b"".join(good))
    print("frame %dx%d want=%d got=%d" % (w, h, n, len(data)))
    if len(data) != n:
        print("size mismatch, abort")
        return 1

    a = np.frombuffer(data, dtype="<u2").reshape(h, w)
    r = ((a >> 11) & 0x1F).astype(np.uint8) << 3
    g = ((a >> 5) & 0x3F).astype(np.uint8) << 2
    b = (a & 0x1F).astype(np.uint8) << 3
    Image.fromarray(np.dstack([r, g, b])).save(out)
    print("wrote", out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
