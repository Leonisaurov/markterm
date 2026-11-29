#!/usr/bin/env python3
"""Crea una barra de progreso nueva con id único (sin colisiones)."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) != 2:
    raise SystemExit("uso: markterm-progress-new.py <0-100>")

os.write(1, b"\n")
emit("9921;%s" % sys.argv[1])
os.write(1, b"\n")
