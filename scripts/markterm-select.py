#!/usr/bin/env python3
"""Registra un <select> y termina; markterm muestra el menú al hacer clic."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 4:
    raise SystemExit("uso: markterm-select.py <id> <etiqueta> <op1|op2|...> [indice]")

sel = sys.argv[-1] if len(sys.argv) > 4 and sys.argv[-1].isdigit() else "0"
opts = sys.argv[3] if sel != sys.argv[-1] else sys.argv[3]
os.write(1, b"\n")
emit("9916;%s;%s;%s;%s" % (sys.argv[1], sys.argv[2], opts, sel))
os.write(1, b"\n")
print("Select listo: clic, escribe 1..N y Enter.", flush=True)
