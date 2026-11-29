#!/usr/bin/env python3
"""Registra un <input> modal y termina; markterm muestra el valor enviado."""
import os
import sys

from markterm_osc import emit, read_reply, require_markterm

require_markterm()
listen = "--listen" in sys.argv
args = [a for a in sys.argv[1:] if a != "--listen"]
if len(args) < 2:
    raise SystemExit("uso: markterm-input.py [--listen] <id> <prompt>")

os.write(1, b"\n")
emit("9911;%s;%s" % (args[0], " ".join(args[1:])))
os.write(1, b"\n")
print("Input listo: escribe y Enter (Esc cancela)", flush=True)

if listen:
    reply = read_reply(30)
    print("VALOR: %s" % reply, flush=True)
