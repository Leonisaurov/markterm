#!/usr/bin/env python3
"""Registra pestañas y termina; markterm cambia de panel al hacer clic."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 4:
    raise SystemExit("uso: markterm-tabs.py <id> <tab1|tab2|...> <body1|body2|...> [indice]")

active = sys.argv[-1] if len(sys.argv) > 4 and sys.argv[-1].isdigit() else "0"
body = sys.argv[3] if active != sys.argv[-1] else sys.argv[3]
os.write(1, b"\n")
emit("9917;%s;%s;%s;%s" % (sys.argv[1], sys.argv[2], body, active))
os.write(1, b"\n")
print("Tabs listas: clic en una pestaña.", flush=True)
