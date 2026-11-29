#!/usr/bin/env python3
"""Muestra: un botón crea un <details> en sitio; el contenido baja y sube."""
import os

from markterm_osc import emit, require_markterm

require_markterm()
for seq in (
    "9908;1;Crear detalles;details|20|Mas info|primera linea~segunda linea~tercera linea",
    "9901;>>> contenido que debe bajar y subir <<<",
    "9903",
):
    os.write(1, b"\n")
    emit(seq)
os.write(1, b"\n")
print("Clic en [ Crear detalles ]; luego clic en > Mas info para plegar.", flush=True)
