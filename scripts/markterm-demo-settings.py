#!/usr/bin/env python3
"""Muestra combinada: checkbox encadena checkbox, slider, select y details."""
import os

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, style

require_markterm()

P = THEMES["aurora"]


def line(payload):
    os.write(1, b"\n")
    emit(payload)


style(P["accent"], P["surface"], "bold")
line("9901; m a r k t e r m  S E T T I N G S ")
style(P["accent_dim"], P["surface"])
line("9903")
style(P["good"], "emerald", "bold")
line("9915;1;Sonido;check|2;0")
style(P["good"], "emerald", "bold")
line("9915;2;Activo;toast|Opcion cambiada|60;1")
style("violet", None, "bold")
line("9920;3;Brillo;50;100")
style("amber", None, "bold")
line("9916;4;Tema;Claro|Oscuro;0")
style("cyan", None, "bold")
line("9913;5;Ayuda;Los clics los gestiona markterm")
style(P["on_accent"], P["good"], "bold")
line("9908;6;Aplicar;toast|Guardado|80")
style(P["accent_dim"], P["surface"])
line("9903")
os.write(1, b"\n")
print("Ajustes: interactúa con cada control y pulsa Aplicar.", flush=True)
