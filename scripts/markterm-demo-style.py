#!/usr/bin/env python3
"""Demo de estilos: todos los elementos cambian de color y atributos.

Tres botones recolorizan una insignia en vivo mediante la acción `style`,
y un medidor se estila con OSC 9933 después de creado.
"""
import os

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, style, style_element

require_markterm()

P = THEMES["aurora"]


def line(payload):
    os.write(1, b"\n")
    emit(payload)


def divider():
    style(P["accent_dim"], P["surface"])
    line("9903")


style(P["accent"], P["surface"], "bold")
line("9901; m a r k t e r m  S T Y L E   L A B ")
style(P["accent_dim"], P["surface"])
line("9903")

style(P["on_accent"], P["good"], "bold")
line("9925;40;AURORA;toast|Tema Aurora|40")
style("green", None, "bold")
line("9907;41;65")
style("blue", None, "bold")
line("9928;42;Medidor;40;100")
# Los estilos también se pueden cambiar después de registrar el elemento.
style_element(42, "violet", None, "bold")
divider()

style(P["text"], None, "bold")
line("9917;1;Paleta|Controles;Aurora activa|Estilos en vivo;0")

# Panel 1 — botones que cambian colores en vivo
line("9927;1")
style("sky", P["surface"], "bold")
line("9908;1;Aurora;style|40|sky|ink|bold+toast|Aurora aplicada|40")
style("lime", P["surface"], "bold")
line("9908;2;Citrus;style|40|lime|ink|bold+toast|Citrus aplicada|40")
style("violet", P["surface"], "bold")
line("9908;3;Orquidea;style|40|violet|white|bold+toast|Orquidea aplicada|40")
style("cyan", None, "underline")
line("9905;https://github.com/Leonisaurov/markterm;Documentacion")
divider()

# Panel 2 — un elemento de cada familia, con su propio color
line("9927;2")
style(P["good"], "emerald", "bold")
line("9915;10;Activo;toast|Checkbox|40;1")
style("amber", None, "bold")
line("9916;11;Tamano;Pequeno|Grande;0")
style("magenta", None, "bold")
line("9923;12;Azul|Verde|Rojo;0")
style("violet", None, "bold")
line("9920;13;Intensidad;60;100")
style(P["text"], "blue", "bold")
line("9919;14;Clave|Valor;A|1;B|2")
style("cyan", None, "bold")
line("9931;15;Nota;;toast|Nota guardada|40")
style("amber", None, "bold")
line("9913;16;Detalles;colores aplicados~atributos SGR activos")
style(P["on_accent"], P["warn"], "bold")
line("9908;17;Aviso;toast|Estilo aplicado|50")
divider()

line("9927;0")
print("Style Lab: pulsa Aurora, Citrus u Orquidea para recolorear AURORA.",
      flush=True)
