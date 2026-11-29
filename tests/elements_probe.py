"""Child helper: registers every element, then logs replies from markterm."""

import os
import sys
import time
import tty

tty.setraw(0)

for sequence in (
    b"\x1b]9905;https://example.com;LINK\x07",
    b"\x1b]9907;1;50\x07",
    b"\x1b]9908;2;OK\x07",
    b"\x1b]9913;3;T;BODY\x07",
):
    os.write(1, sequence + b"\n")
time.sleep(0.2)
os.write(1, b"\x1b]9911;4;Name:\x07\n")

data = bytearray()
while b"END" not in data:
    chunk = os.read(0, 1)
    if not chunk:
        break
    data.extend(chunk)

with open(sys.argv[1], "wb") as out:
    out.write(data)
