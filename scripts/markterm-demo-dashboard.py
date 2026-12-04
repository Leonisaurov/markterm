#!/usr/bin/env python3
"""Muestra combinada: tabs + tabla + progress + botón con acciones encadenadas.

Demuestra composición real: el botón "Refrescar" cambia tab, selecciona fila,
avanza la barra y muestra un toast, todo manejado por markterm.
"""
import os

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, style

require_markterm()

P = THEMES["aurora"]


def line(payload):
    os.write(1, b"\n")
    emit(payload)


style(P["accent"], P["surface"], "bold")
line("9901; m a r k t e r m  D A S H B O A R D ")
style(P["accent_dim"], P["surface"])
line("9903")
style(P["text"], P["accent_dim"], "bold")
line("9917;1;Resumen|Detalles;todo correcto|detalle tecnico;0")
style(P["text"], "blue", "bold")
line("9919;2;Nombre|Estado;SRV1|UP;SRV2|DOWN;SRV3|UP")
style("green", None, "bold")
line("9907;3;70")
style(P["on_accent"], P["accent"], "bold")
line("9908;4;Refrescar;tab|1|1+row|2|2+progress|3|10+toast|Actualizado|60")
style("cyan", None, "underline")
line("9905;https://github.com/Leonisaurov/markterm;Repo")
style(P["accent_dim"], P["surface"])
line("9903")
os.write(1, b"\n")
print("Dashboard: click en Refrescar o cambia tab/fila manualmente.", flush=True)
