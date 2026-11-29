import os
#!/usr/bin/env python3
"""Pinta una línea de separación blanca (<hr>) en la fila actual."""
from markterm_osc import emit, require_markterm

require_markterm()
os.write(1, b"\n")
emit("9903")
os.write(1, b"\n")
print("separador creado", flush=True)
