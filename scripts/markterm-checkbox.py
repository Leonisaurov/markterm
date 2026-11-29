#!/usr/bin/env python3
"""Registra un checkbox y termina; markterm ejecuta su acción al marcarlo."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 4:
    raise SystemExit("uso: markterm-checkbox.py <id> <etiqueta> <accion> [0/1]")

state = sys.argv[-1] if len(sys.argv) > 4 and sys.argv[-1] in ("0", "1") else "0"
action = " ".join(sys.argv[3:-1] if state in ("0", "1") and len(sys.argv) > 4
                  else sys.argv[3:])
os.write(1, b"\n")
emit("9915;%s;%s;%s;%s" % (sys.argv[1], sys.argv[2], action, state))
os.write(1, b"\n")
print("Checkbox listo: clic para marcar.", flush=True)
