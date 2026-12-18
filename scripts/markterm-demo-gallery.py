#!/usr/bin/env python3
"""Galería interactiva integral de markterm en el flujo normal de la shell.

No usa pantalla alternativa ni ocupa toda la terminal: registra los elementos
en sus líneas y termina, dejando el prompt de la shell debajo. Los controles
siguen vivos (clics, pestañas, slider, Details, listas, tablas, imagen, vídeo
si se lanza aparte), se puede escribir normalmente, desplazarse por el
historial y volver a interactuar con ellos.

Ejecutar dentro de markterm:
  python3 scripts/markterm-demo-gallery.py
"""
import os

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, offset, reset_offset, reset_style, style

require_markterm()

P = THEMES["aurora"]
IMAGE_A = "/tmp/markterm-gallery-aurora.ppm"
IMAGE_B = "/tmp/markterm-gallery-ocean.ppm"


def write_ppm(path, top, bottom):
    width, height = 32, 12
    with open(path, "wb") as f:
        f.write(b"P6\n%d %d\n255\n" % (width, height))
        for y in range(height):
            t = y / float(height - 1)
            r = int(top[0] + (bottom[0] - top[0]) * t)
            g = int(top[1] + (bottom[1] - top[1]) * t)
            b = int(top[2] + (bottom[2] - top[2]) * t)
            row = bytearray()
            for x in range(width):
                shade = 40 + x * 6
                row.extend((min(255, r + shade) // 2, min(255, g + shade) // 2,
                            min(255, b + shade) // 2))
            f.write(bytes(row))


write_ppm(IMAGE_A, (20, 120, 220), (240, 180, 80))
write_ppm(IMAGE_B, (10, 60, 130), (40, 220, 200))


def line(payload=None, group=0, newline=True):
    if newline:
        os.write(1, b"\n")
    emit("9927;%d" % group)
    if payload:
        emit(payload)


def style_line(payload, group=0, fg=None, bg=None, attrs=None):
    reset_offset()
    style(fg, bg, attrs)
    line(payload, group)


# Cabecera (siempre visible, grupo 0).
style(P["accent"], P["surface"], "bold")
line("9901; m a r k t e r m  G A L E R I A  I N T E G R A L ")
style(P["accent_dim"], P["surface"])
line("9903")
style(P["on_accent"], P["good"], "bold")
line("9925;30;GALERIA LISTA;toast|Galeria cargada|60")
reset_style()

# Pestañas principales: controlan los paneles 1..3.
style(P["text"], P["accent_dim"], "bold")
line("9917;1;Basicos|Formulario|Datos;Elementos base|Controles de formulario|Datos y estado;0")

# --- Panel 1: básicos (grupo 1) ------------------------------------------
offset(0)
style("cyan", None, "underline")
line("9905;https://github.com/Leonisaurov/markterm;Documentacion de markterm")
style(P["on_accent"], P["accent"], "bold")
line("9908;10;Pulsar;progress|2|15+toast|Boton pulsado|60")
style(P["good"], "emerald", "bold")
line("9915;11;Acepto las pruebas;toast|Checkbox cambiado|40;1")
style("violet", None, "bold")
line("9920;12;Slider arrastrable;40;100")
style(P["accent"], None, "bold")
line("9936;14;Actividad;8,15,12,22,30,26,34,41,38,47,52,44;100")
style("amber", None, "bold")
line("9907;2;30")
style("green", None, "bold")
line("9928;23;Carga;55;100")
style("magenta", None, "bold")
line("9923;22;S|M|L;1")
style("amber", None, "bold")
line("9913;13;Detalles anidados (clic);Primera linea~Segunda linea~+ Hijo anidado|Contenido del hijo^Otra linea del hijo")
style("sky", None, "bold")
line("9937;90;Aurora;%s" % IMAGE_A)
style(P["on_accent"], P["accent"], "bold")
line("9908;91;Ver Oceano;imageload|90|%s+toast|Imagen cambiada|60" % IMAGE_B)
reset_offset()

# --- Panel 2: formulario (grupo 2) ---------------------------------------
offset(0)
style("sky", None, "bold")
line("9931;20;Nombre;;toast|Editado|60", group=2)
style("amber", None, "bold")
line("9916;21;Opcion;A|B|C;1", group=2)
style("green", None, "bold")
line("9915;24;Recibir aviso;toast|Aviso activado|60;0", group=2)
style(P["on_accent"], P["warn"], "bold")
line("9908;25;Abrir dialogo;dialog|26|Que deseas hacer?", group=2)
style(P["on_accent"], P["accent"], "bold")
line("9908;27;Pedir texto;input|28|Escribe un valor:", group=2)
style("blue", None, "bold")
line("9928;29;Progreso del formulario;70;100", group=2)

# --- Panel 3: datos y estado (grupo 3) -----------------------------------
style(P["text"], P["accent_dim"], "bold")
line("9919;30;Servidor|Carga;web-1|42;web-2|12;db-1|87", group=3)
style(P["on_accent"], P["accent"], "bold")
line("9908;31;Ordenar tabla;tablesort|30|1+toast|Tabla ordenada|60", group=3)
style(P["text"], P["accent_dim"], "bold")
line("9919;32;Tarea|Puntos;API|20~Web|5~Docs|12", group=3)
style(P["on_accent"], P["accent"], "bold")
line("9908;33;Ordenar multilinea;tablesort|32|1+toast|Tabla multilinea ordenada|60", group=3)
style("sky", None, "bold")
line("9940;34;Elementos;uno|dos|tres|cuatro|cinco|seis|siete|ocho;0;4", group=3)
style(P["on_accent"], P["accent"], "bold")
line("9908;35;Lista arriba;listscroll|34|-2+toast|Lista desplazada|40", group=3)
style("violet", None, "bold")
line("9939;37;Acciones;Saludar=toast|Hola desde el menu|60"
     "~Cargar=progress|4|25+toast|Cargando|80"
     "~Limpiar=close|38;0", group=3)
style(P["accent"], None, "bold")
line("9938;38;Animando;braille", group=3)
style("green", None, "bold")
line("9907;4;15", group=3)

# --- Pestañas independientes (grupo 0) con paneles propios (10 y 11) -----
style(P["text"], P["accent_dim"], "bold")
line("9917;40;Extra A|Extra B;Panel independiente A|Panel independiente B;0;10")
style("teal", None, "bold")
line("9934;50;Panel independiente A activo", group=10)
style("violet", None, "bold")
line("9920;51;Volumen extra;60;100", group=10)
style("violet", None, "bold")
line("9934;52;Panel independiente B activo", group=11)
style("green", None, "bold")
line("9928;53;Medidor B;30;100", group=11)

# --- Pie siempre visible: composición y acciones encadenadas -------------
style(P["accent_dim"], P["surface"])
line("9903")
style(P["on_accent"], P["accent"], "bold")
line("9908;60;Crear detalle;details|61|Detalle creado desde boton|Linea A~Linea B+toast|Detalle creado|60")
style(P["on_accent"], P["good"], "bold")
line("9908;62;Volver a Basicos;tab|1|0+tab|40|0+group|1+toast|En Basicos|40")
style("sky", None, "bold")
line("9934;63;Comandos: escribe abajo, rueda/PgUp para historial y vuelve a pulsar")
reset_style()
reset_offset()

# La shell queda disponible debajo de la galería.
os.write(1, b"\n")
print("Galeria lista: prueba cada control o ejecuta otros scripts; "
      "el prompt de la shell sigue activo debajo.", flush=True)
