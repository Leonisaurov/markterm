#!/usr/bin/env python3
"""Registra un slider y termina; markterm ajusta el valor al hacer clic."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 5:
    raise SystemExit("uso: markterm-slider.py <id> <etiqueta> <valor> <max>")

os.write(1, b"\n")
emit("9920;%s;%s;%s;%s" % tuple(sys.argv[1:5]))
os.write(1, b"\n")
print("Slider listo: clic en la barra para ajustar.", flush=True)
