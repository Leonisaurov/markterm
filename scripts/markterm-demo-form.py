#!/usr/bin/env python3
"""Muestra combinada: checkbox + select + slider + barra + botones + toast."""
import os

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, style

require_markterm()

P = THEMES["aurora"]


def line(payload):
    os.write(1, b"\n")
    emit(payload)


style(P["accent"], P["surface"], "bold")
line("9901; m a r k t e r m  F O R M ")
style(P["accent_dim"], P["surface"])
line("9903")
style("green", None, "bold")
line("9907;5;20")
style(P["on_accent"], P["accent"], "bold")
line("9908;6;Subir;progress|5|10")
style(P["good"], "emerald", "bold")
line("9915;1;Acepto;toast|Aceptado|60;0")
style("amber", None, "bold")
line("9916;2;Pais;ES|MX|AR;0")
style("violet", None, "bold")
line("9920;3;Volumen;50;100")
style(P["on_accent"], P["good"], "bold")
line("9908;4;Enviar;toast|Formulario enviado|80")
style(P["accent_dim"], P["surface"])
line("9903")
os.write(1, b"\n")
print("Formulario: marca, elige, ajusta y pulsa Enviar/Subir.", flush=True)
