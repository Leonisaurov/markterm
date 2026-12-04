#!/usr/bin/env python3
"""Demo TUI: cliente HTTP (edit + botón + curl + historial visible)."""
import os
import shlex
import tempfile

from markterm_osc import emit, require_markterm

require_markterm()

URL_ID = 10
SEND_ID = 11
STATUS_ID = 12
HIST_ID = 13
CLEAR_ID = 14
LAT_ID = 15

helper = os.path.join(os.path.dirname(__file__), "markterm-http-helper.py")
log_path = os.path.join(tempfile.gettempdir(), f"markterm-http-{os.getpid()}.log")


def line(payload=None):
    os.write(1, b"\n")
    if payload:
        emit(payload)


default_cmd = (
    f"python3 {shlex.quote(helper)} '%v{URL_ID}' {STATUS_ID} {HIST_ID} {LAT_ID} {shlex.quote(log_path)}"
)

line("9901; m a r k t e r m  H T T P ")
line("9903")
line(f"9931;{URL_ID};URL;https://httpbin.org/get;spawn|{default_cmd}")
line(f"9908;{SEND_ID};Enviar;spawn|{default_cmd}")
line(f"9908;{CLEAR_ID};Limpiar;text|{STATUS_ID}|Listo+body|{HIST_ID}|(sin peticiones)+details|{HIST_ID}|0")
line(f"9925;{STATUS_ID};Listo;idle")
line(f"9936;{LAT_ID};Latencia;;1000;ms")
line("9903")
line(f"9913;{HIST_ID};Historial;(sin peticiones)")
line("9903")
print("Edita la URL y pulsa Enviar (o Enter). El resultado se apila en Historial.", flush=True)
