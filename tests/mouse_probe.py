"""Child helper: ask the bridge for mouse reports and log what the child gets."""

import os
import sys
import tty

tty.setraw(0)
os.write(1, b"\x1b[?1000h")  # request mouse reports from markterm

data = bytearray()
while b"END" not in data:
    chunk = os.read(0, 1)
    if not chunk:
        break
    data.extend(chunk)

with open(sys.argv[1], "wb") as out:
    out.write(data)
