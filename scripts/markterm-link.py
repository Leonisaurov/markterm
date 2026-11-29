#!/usr/bin/env python3
"""Registra un enlace y termina; markterm muestra la URL al hacer clic."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 3:
    raise SystemExit("uso: markterm-link.py <url> <etiqueta>")

url, label = sys.argv[1], " ".join(sys.argv[2:])
os.write(1, b"\n")
emit("9905;%s;%s" % (url, label))
os.write(1, b"\n")
print("Enlace listo: %s" % label, flush=True)
