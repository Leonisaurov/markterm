#!/usr/bin/env python3
"""Demo de estrés: actualiza elementos, usa scrollback, modal y toast.

Ejecutar dentro de markterm:
  ./markterm python3 scripts/markterm-stress.py
"""
import os
import time

from markterm_osc import emit, require_markterm

require_markterm()


def line(payload=None):
    os.write(1, b"\n")
    if payload:
        emit(payload)


for i in range(15):
    print(f"Linea de scrollback {i:02d}", flush=True)

line("9901; m a r k t e r m  S T R E S S ")
line("9903")
line("9928;1;CPU;10;100")
line("9928;2;MEM;20;100")
line("9919;3;Srv|Estado;A|UP;B|UP;C|UP")
line("9908;4;Burst;meter|1|20+meter|2|15+row|3|1+toast|Burst|40")
line("9903")
print("Stress: observa barras, tabla, toast y scrollback. Ctrl-C para salir.", flush=True)

for i in range(30):
    emit(f"9922;1;{10 + (i * 3) % 90}")
    emit(f"9922;2;{20 + (i * 5) % 80}")
    if i % 10 == 0:
        emit("9918;9;tick;30")
    time.sleep(0.1)
