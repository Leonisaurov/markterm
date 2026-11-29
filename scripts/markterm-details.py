#!/usr/bin/env python3
"""Crea un bloque <details> plegable y termina; el estado vive en markterm."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 4:
    raise SystemExit("uso: markterm-details.py <id> <resumen> <cuerpo>")
os.write(1, b"\n")
emit("9913;%s;%s;%s" % (sys.argv[1], sys.argv[2], " ".join(sys.argv[3:])))
os.write(1, b"\n")
print("Haz clic en el resumen para expandirlo.", flush=True)
