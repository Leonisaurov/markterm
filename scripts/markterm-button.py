#!/usr/bin/env python3
"""Registra un botón y termina; markterm ejecuta su acción al hacer clic."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 4:
    raise SystemExit("uso: markterm-button.py <id> <etiqueta> <accion>")

bid, label = sys.argv[1], sys.argv[2]
action = " ".join(sys.argv[3:])
os.write(1, b"\n")
emit("9908;%s;%s;%s" % (bid, label, action))
os.write(1, b"\n")
print("Botón listo: %s (clic = %s)" % (label, action), flush=True)
