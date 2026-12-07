#!/usr/bin/env python3
"""Registra un <spinner>; markterm dibuja el frame y lo anima con vt_tick."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 3:
    raise SystemExit(
        "uso: markterm-spinner.py <id> <etiqueta> [braille|line|blocks|pulse]"
    )

style = sys.argv[3] if len(sys.argv) > 3 else "braille"
os.write(1, b"\n")
emit("9938;%s;%s;%s" % (sys.argv[1], sys.argv[2], style))
os.write(1, b"\n")
print("Spinner listo: %s" % style, flush=True)
