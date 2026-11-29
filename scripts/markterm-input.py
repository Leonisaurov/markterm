#!/usr/bin/env python3
"""Crea un <input> modal y muestra el valor enviado."""
import sys

from markterm_osc import emit, read_reply, require_markterm

require_markterm()
if len(sys.argv) < 3:
    raise SystemExit("uso: markterm-input.py <id> <prompt>")
emit("9911;%s;%s" % (sys.argv[1], " ".join(sys.argv[2:])))
reply = read_reply(60)
print("VALOR: %s" % reply, flush=True)
