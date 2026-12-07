#!/usr/bin/env python3
"""Demo de <menu>, <list> y <spinner>.

El spinner lo anima `vt_tick` dentro de markterm: este script termina y la
animación sigue, sin procesos hijos ni bucles que bloqueen la shell.
"""
import os

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, style

require_markterm()

P = THEMES["aurora"]


def line(payload=None):
    os.write(1, b"\n")
    if payload:
        emit(payload)


style(P["accent"], P["surface"], "bold")
line("9901; m a r k t e r m  W I D G E T S ")
style(P["accent_dim"], P["surface"])
line("9903")

style("violet", None, "bold")
line("9939;1;Acciones;Saludar=toast|Hola desde el menu|60"
     "~Cargar=progress|4|25+toast|Cargando|80"
     "~Apagar=toast|Listo|40;0")
style("sky", None, "bold")
line("9940;2;Servidores;web-1|web-2|db-1|cache-1|worker-1;0;4")
style(P["accent"], None, "bold")
line("9938;3;Sincronizando;braille")
style("green", None, "bold")
line("9907;4;15")

style(P["accent_dim"], P["surface"])
line("9903")
os.write(1, b"\n")
print("Widgets: clic en Acciones para desplegar, elige una fila de Servidores "
      "y verás el spinner animarse solo.", flush=True)
