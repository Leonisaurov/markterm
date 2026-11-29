#!/usr/bin/env python3
"""Actualiza una barra de progreso ya creada."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) != 3:
    raise SystemExit("uso: markterm-progress-set.py <id> <0-100>")
os.write(1, b"\n")
emit("9907;%s;%s" % (sys.argv[1], sys.argv[2]))
os.write(1, b"\n")
print("progress %s -> %s%%" % (sys.argv[1], sys.argv[2]), flush=True)
