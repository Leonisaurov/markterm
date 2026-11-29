#!/usr/bin/env python3
"""Registra un campo de texto editable y termina; markterm gestiona el foco."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 3:
    raise SystemExit("uso: markterm-edit.py <id> <etiqueta> [valor] [accion]")

payload = "9931;%s;%s;%s" % (sys.argv[1], sys.argv[2],
                              sys.argv[3] if len(sys.argv) > 3 else "")
if len(sys.argv) > 4:
    payload += ";" + ";".join(sys.argv[4:])
os.write(1, b"\n")
emit(payload)
os.write(1, b"\n")
