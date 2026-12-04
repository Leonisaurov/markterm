#!/usr/bin/env python3
"""Registra un <sparkline>; markterm dibuja el historial y el último valor."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 4:
    raise SystemExit(
        "uso: markterm-sparkline.py <id> <etiqueta> <v1,v2,...> [max]"
    )

max_value = sys.argv[4] if len(sys.argv) > 4 else "100"
os.write(1, b"\n")
emit("9936;%s;%s;%s;%s" % (sys.argv[1], sys.argv[2], sys.argv[3], max_value))
os.write(1, b"\n")
print("Sparkline listo: clic para ver el último valor.", flush=True)
