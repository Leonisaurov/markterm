#!/usr/bin/env python3
"""Crea un enlace y muestra los clics que recibe."""
import sys

from markterm_osc import emit, listen, require_markterm

require_markterm()
if len(sys.argv) < 3:
    raise SystemExit("uso: markterm-link.py <url> <etiqueta>")
url, label = sys.argv[1], " ".join(sys.argv[2:])
emit("9905;%s;%s" % (url, label))
listen("clics en <%s>" % label, "9905;")
