#!/usr/bin/env python3
"""Galería visual de elementos de markterm, con paleta Aurora.

Ejecutar dentro de markterm:
  ./markterm python3 scripts/markterm-gallery.py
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
line("9901; m a r k t e r m  G A L L E R Y ")
style(P["accent_dim"], P["surface"])
line("9903")
style(P["on_accent"], P["good"], "bold")
line("9925;30;INFO;toast|Galeria cargada|60")
style(P["text"], P["accent_dim"], "bold")
line("9917;1;Basicos|Form|Datos;Elementos base|Formularios|Datos y estado;0")
style(P["accent_dim"], P["surface"])
line("9903")

# Panel 1 — componentes básicos
line("9927;1")
style("cyan", None, "underline")
line("9905;https://github.com/Leonisaurov/markterm;Link de ejemplo")
style(P["on_accent"], P["accent"], "bold")
line("9908;10;Boton;toast|Boton pulsado|60")
style(P["good"], "emerald", "bold")
line("9915;11;Checkbox;toast|Checkbox cambiado|40;1")
style("violet", None, "bold")
line("9920;12;Slider;40;100")
style(P["accent"], None, "bold")
line("9936;14;Actividad;8,15,12,22,30,26,34,41,38,47,52,44;100")
style("amber", None, "bold")
line("9913;13;Detalles;primera linea~segunda linea")
style(P["accent_dim"], P["surface"])
line("9903")

# Panel 2 — formularios
line("9927;2")
style("sky", None, "bold")
line("9931;20;Nombre;;toast|Editado|40")
style("amber", None, "bold")
line("9916;21;Opcion;A|B|C;1")
style("magenta", None, "bold")
line("9923;22;S|M|L;1")
style("blue", None, "bold")
line("9928;23;Carga;55;100")
style(P["on_accent"], P["warn"], "bold")
line("9908;24;Aplicar;progress|23|20+toast|Aplicado|60")
style(P["accent_dim"], P["surface"])
line("9903")

# Panel 3 — estado
line("9927;3")
style(P["text"], P["accent_dim"], "bold")
line("9919;30;Nombre|Estado;SRV1|UP;SRV2|DOWN;SRV3|UP")
style("green", None, "bold")
line("9907;31;70")
style(P["on_accent"], P["good"], "bold")
line("9908;32;Refrescar;row|30|1+progress|31|15+toast|Actualizado|60")
style(P["accent_dim"], P["surface"])
line("9903")

line("9927;0")
print("Galería: cambia pestañas y prueba cada control. Ctrl-C para salir.", flush=True)
