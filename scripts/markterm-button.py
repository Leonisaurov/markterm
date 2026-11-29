#!/usr/bin/env python3
"""Registra un botón y termina; markterm muestra la acción al hacer clic."""
import os
import sys

from markterm_osc import emit, read_reply, require_markterm

require_markterm()
listen = "--listen" in sys.argv
args = [a for a in sys.argv[1:] if a != "--listen"]
if len(args) < 3:
    raise SystemExit("uso: markterm-button.py [--listen] <id> <etiqueta> [accion]")

bid, label = args[0], args[1]
action = " ".join(args[2:]) or "click"
os.write(1, b"\n")
emit("9908;%s;%s;%s" % (bid, label, action))
os.write(1, b"\n")
print("Botón listo: %s (clic = %s)" % (label, action), flush=True)

if listen:
    reply = read_reply(30)
    print("EVENTO: %s" % (reply or "sin clic"), flush=True)
