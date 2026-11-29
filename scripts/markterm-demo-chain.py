#!/usr/bin/env python3
"""Muestra: un botón crea dos elementos a la vez (details + mark)."""
import os

from markterm_osc import emit, require_markterm

require_markterm()
os.write(1, b"\n")
emit("9908;5;Mostrar;details|20|Detalles|cuerpo oculto+mark|Nuevo mark")
os.write(1, b"\n")
print("Clic en [ Mostrar ]: aparecen details y un mark.", flush=True)
