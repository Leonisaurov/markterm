#!/usr/bin/env python3
"""Pinta un <mark> con el texto dado."""
import sys

from markterm_osc import emit, require_markterm

require_markterm()
text = " ".join(sys.argv[1:]) or "Hola desde markterm"
emit("9901;" + text)
print("mark creado: %s" % text, flush=True)
