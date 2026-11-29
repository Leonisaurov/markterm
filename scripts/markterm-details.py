#!/usr/bin/env python3
"""Crea un bloque <details> plegable."""
import sys
import time

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 4:
    raise SystemExit("uso: markterm-details.py <id> <resumen> <cuerpo>")
emit("9913;%s;%s;%s" % (sys.argv[1], sys.argv[2], " ".join(sys.argv[3:])))
print("Haz clic en el resumen para expandirlo.", flush=True)
try:
    time.sleep(60)
except KeyboardInterrupt:
    pass
