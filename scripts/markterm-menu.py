#!/usr/bin/env python3
"""Registra un <menu> desplegable con acciones por ítem.

Cada ítem es `etiqueta[=accion]` y los ítems se separan con `~`. Sin acción,
el ítem ejecuta la acción genérica del menú. El script termina enseguida:
markterm conserva el menú y abre el desplegable al hacer clic.
"""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 4:
    raise SystemExit(
        "uso: markterm-menu.py <id> <etiqueta> <item[=accion]~...> [indice]"
    )

selected = sys.argv[4] if len(sys.argv) > 4 and sys.argv[4].isdigit() else "0"
os.write(1, b"\n")
emit("9939;%s;%s;%s;%s" % (sys.argv[1], sys.argv[2], sys.argv[3], selected))
os.write(1, b"\n")
print("Menu listo: clic para desplegar; 1..N o flechas y Enter para elegir.",
      flush=True)
