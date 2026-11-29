#!/usr/bin/env python3
"""Muestra combinada: checkbox + select + slider + barra + botones + toast."""
import os

from markterm_osc import emit, require_markterm

require_markterm()
for seq in (
    "9907;5;20",
    "9908;6;Subir;progress|5|10",
    "9915;1;Acepto;toast|Aceptado|60;0",
    "9916;2;Pais;ES|MX|AR;0",
    "9920;3;Volumen;50;100",
    "9908;4;Enviar;toast|Formulario enviado|80",
):
    os.write(1, b"\n")
    emit(seq)
os.write(1, b"\n")
print("Formulario: marca, elige, ajusta y pulsa Enviar.", flush=True)
