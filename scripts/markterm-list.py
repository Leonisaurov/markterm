#!/usr/bin/env python3
"""Registra un <list> (ListView) multilínea y termina.

Los ítems se separan con `|`; `filas` limita el alto visible (0 = automático,
hasta 5). Las filas son texto real de la pantalla, así que scrollean con ella.
"""
import os
import sys

from markterm_osc import emit, require_markterm

require_markterm()
if len(sys.argv) < 4:
    raise SystemExit(
        "uso: markterm-list.py <id> <titulo> <item1|item2|...> [indice] [filas]"
    )

index = sys.argv[4] if len(sys.argv) > 4 and sys.argv[4].isdigit() else "0"
rows = sys.argv[5] if len(sys.argv) > 5 and sys.argv[5].isdigit() else "0"
os.write(1, b"\n")
emit("9940;%s;%s;%s;%s;%s" % (sys.argv[1], sys.argv[2], sys.argv[3], index, rows))
os.write(1, b"\n")
print("Lista lista: clic en una fila para seleccionarla.", flush=True)
