#!/usr/bin/env python3
"""Pinta un <mark> con el texto dado."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
text = " ".join(sys.argv[1:]) or "Hola desde markterm"
os.write(1, b"\n")
emit("9901;" + text)
os.write(1, b"\n")
print("mark creado: %s" % text, flush=True)
