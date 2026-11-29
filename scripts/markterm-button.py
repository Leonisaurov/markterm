#!/usr/bin/env python3
"""Crea un botón y ejecuta una acción al hacer clic."""
import sys

from markterm_osc import emit, listen, read_reply, require_markterm

require_markterm()
if len(sys.argv) < 3:
    raise SystemExit("uso: markterm-button.py <id> <etiqueta> [accion]")
bid, label = sys.argv[1], sys.argv[2]
action = " ".join(sys.argv[3:]) or "sin accion"
emit("9908;%s;%s" % (bid, label))
reply = read_reply(60)
print("EVENTO: %s" % reply, flush=True)
print("ACCION: %s" % action, flush=True)
try:
    listen("mas clics en <%s>" % label, "9910;%s;click" % bid)
except KeyboardInterrupt:
    pass
