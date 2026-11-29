#!/usr/bin/env python3
"""Registra un <dialog> modal y termina; markterm muestra el valor enviado."""
import os
import sys

from markterm_osc import emit, read_reply, require_markterm

require_markterm()
listen = "--listen" in sys.argv
args = [a for a in sys.argv[1:] if a != "--listen"]
if len(args) < 2:
    raise SystemExit("uso: markterm-dialog.py [--listen] <id> <prompt>")

os.write(1, b"\n")
emit("9912;%s;%s" % (args[0], " ".join(args[1:])))
os.write(1, b"\n")
print("Diálogo listo: escribe y Enter (Esc cancela)", flush=True)

if listen:
    reply = read_reply(30)
    print("DIALOGO: %s" % reply, flush=True)
