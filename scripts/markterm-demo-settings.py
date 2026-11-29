#!/usr/bin/env python3
"""Muestra combinada: checkbox encadena checkbox, slider, select y details."""
import os

from markterm_osc import emit, require_markterm

require_markterm()
for seq in (
    "9915;1;Sonido;check|2;0",
    "9915;2;Activo;toast|Opcion cambiada|60;1",
    "9920;3;Brillo;50;100",
    "9916;4;Tema;Claro|Oscuro;0",
    "9913;5;Ayuda;Los clics los gestiona markterm",
    "9908;6;Aplicar;toast|Guardado|80",
):
    os.write(1, b"\n")
    emit(seq)
os.write(1, b"\n")
print("Ajustes: marcas, desmarcas, adjusts y aplicas.", flush=True)
