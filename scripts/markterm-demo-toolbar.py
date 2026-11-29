#!/usr/bin/env python3
"""Muestra: barra con botones + y -, enlace y separator."""
import os

from markterm_osc import emit, require_markterm

require_markterm()
os.write(1, b"\n")
emit("9921;30")                 # barra nueva con id propio
os.write(1, b"\n")
emit("9908;2;+;progress|0|10")  # id 0 = última barra creada
os.write(1, b"\n")
emit("9908;3;-;progress|0|-10")
os.write(1, b"\n")
emit("9905;https://github.com/Leonisaurov/markterm;Repo")
os.write(1, b"\n")
emit("9903")
os.write(1, b"\n")
print("Clic en + / - para mover la barra; clic en Repo para ver la URL.", flush=True)
