#!/usr/bin/env python3
"""Registra un <dialog> modal y termina; markterm muestra el valor enviado."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 3:
    raise SystemExit("uso: markterm-dialog.py <id> <prompt>")

os.write(1, b"\n")
emit("9912;%s;%s" % (sys.argv[1], " ".join(sys.argv[2:])))
os.write(1, b"\n")
print("Diálogo listo: escribe y Enter (Esc cancela)", flush=True)
