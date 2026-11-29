#!/usr/bin/env python3
"""Registra un enlace y termina; markterm muestra la URL al hacer clic."""
import os
import sys

from markterm_osc import emit, read_reply, require_markterm

require_markterm()
listen = "--listen" in sys.argv
args = [a for a in sys.argv[1:] if a != "--listen"]
if len(args) < 2:
    raise SystemExit("uso: markterm-link.py [--listen] <url> <etiqueta>")

url, label = args[0], " ".join(args[1:])
os.write(1, b"\n")
emit("9905;%s;%s" % (url, label))
os.write(1, b"\n")
print("Enlace listo: %s" % label, flush=True)

if listen:
    reply = read_reply(30)
    print("EVENTO: %s" % (reply or "sin clic"), flush=True)
