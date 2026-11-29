#!/usr/bin/env python3
"""Muestra: un botón abre un diálogo; markterm gestiona todo internamente."""
import os

from markterm_osc import emit, require_markterm

require_markterm()
os.write(1, b"\n")
emit("9907;1;0")
os.write(1, b"\n")
emit("9908;9;Abrir dialogo;dialog|10|Continuar?")
os.write(1, b"\n")
print("Clic en [ Abrir dialogo ]; escribe y Enter en el dialogo.", flush=True)
