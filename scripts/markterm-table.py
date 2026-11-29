#!/usr/bin/env python3
"""Registra una tabla/lista; clic para seleccionar la fila siguiente."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 4:
    raise SystemExit("uso: markterm-table.py <id> <cabecera> <fila1> [fila2 ...]")

payload = "9919;%s;%s" % (sys.argv[1], sys.argv[2])
for row in sys.argv[3:]:
    payload += ";" + row
os.write(1, b"\n")
emit(payload)
os.write(1, b"\n")
print("Tabla lista: clic para cambiar de fila.", flush=True)
