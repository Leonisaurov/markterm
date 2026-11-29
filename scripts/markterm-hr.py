#!/usr/bin/env python3
"""Pinta una línea de separación blanca (<hr>) en la fila actual."""
from markterm_osc import emit, require_markterm

require_markterm()
emit("9903")
print("separador creado", flush=True)
