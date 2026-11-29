#!/usr/bin/env python3
"""Fija la velocidad de los <mark> (1..60 celdas/segundo)."""
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) != 2 or not sys.argv[1].isdigit():
    raise SystemExit("uso: markterm-speed.py <cps>")
emit("9904;" + sys.argv[1])
print("velocidad: %s cps" % sys.argv[1], flush=True)
