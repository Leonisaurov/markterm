#!/usr/bin/env python3
"""Muestra una notificación flotante que se cierra sola."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 3:
    raise SystemExit("uso: markterm-toast.py <id> <texto> [ticks]")

ticks = sys.argv[-1] if len(sys.argv) > 3 and sys.argv[-1].isdigit() else "40"
text = " ".join(sys.argv[2:-1] if len(sys.argv) > 3 else sys.argv[2:])
os.write(1, b"\n")
emit("9918;%s;%s;%s" % (sys.argv[1], text, ticks))
os.write(1, b"\n")
print("Toast enviado.", flush=True)
