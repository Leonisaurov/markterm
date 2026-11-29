#!/usr/bin/env python3
"""Ejemplo: barra de progreso y botón que la incrementa al hacer clic."""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
os.write(1, b"\n")
emit("9907;1;0")                    # progress id=1 al 0%
os.write(1, b"\n")
emit("9908;9;Subir;progress:1:10")  # botón id=9, acción interna
os.write(1, b"\n")
print("Haz clic en [ Subir ]: la barra sube 10% cada vez.", flush=True)
