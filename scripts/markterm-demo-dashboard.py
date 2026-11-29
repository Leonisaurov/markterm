#!/usr/bin/env python3
"""Muestra combinada: tabs + tabla + progress + botón con dos acciones."""
import os

from markterm_osc import emit, require_markterm

require_markterm()
for seq in (
    "9917;1;Resumen|Detalles;todo correcto|detalle tecnico;0",
    "9919;2;Nombre|Estado;SRV1|UP;SRV2|DOWN;SRV3|UP",
    "9907;3;70",
    "9908;4;Refrescar;tab|1|1+row|2|2+progress|3|10+toast|Actualizado|60",
    "9905;https://github.com/Leonisaurov/markterm;Repo",
):
    os.write(1, b"\n")
    emit(seq)
os.write(1, b"\n")
print("Dashboard: cambia pestaña, fila, barra y recibe un toast.", flush=True)
