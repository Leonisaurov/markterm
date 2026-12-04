#!/usr/bin/env python3
"""markterm Studio: panel de control de dos columnas hecho con elementos.

Cada sección ocupa el mismo viewport de 6 filas: datos a la izquierda y
acciones a la derecha, separados por una regla fija. La cabecera, el divisor y
el pie son ANSI; el resto son elementos de markterm (incluido un sparkline de
CPU en Estado), y sus acciones las ejecuta el puente. Ningún script se queda
escuchando.
"""
import os
import shlex

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, offset, reset_offset, reset_style, style

require_markterm()

P = THEMES["aurora"]
CARD = "#1e293b"
VIEWPORT = 6

try:
    _columns = os.get_terminal_size(1).columns
except OSError:
    _columns = 0
# En un PTY sin winsize (snapshots) usa el mismo 80x24 que markterm.
WIDTH = _columns or 80
MIN_WIDTH = 80

# El layout de dos columnas no cabe en menos de 80 columnas. Mejor avisar y
# terminar que dibujar barras de 80 celdas en una terminal de 60 y envolverlo.
if WIDTH < MIN_WIDTH:
    print("markterm Studio necesita al menos %d columnas (actual: %d)."
          % (MIN_WIDTH, WIDTH), flush=True)
    print("Amplía la terminal y vuelve a ejecutar.", flush=True)
    raise SystemExit(1)

LEFT = 3
RIGHT = max(47, WIDTH - 32)
DIVIDER = RIGHT - 3
LEFT_W = DIVIDER - LEFT - 1
RIGHT_W = WIDTH - RIGHT - 2

DEEP = (8, 15, 30)
SURFACE = (15, 23, 42)
RULE = (51, 65, 85)
TEXT = (203, 213, 225)
MUTED = (100, 116, 139)
ACCENT = (56, 189, 248)
GOOD = (74, 222, 128)
INK = (2, 6, 23)

HELPER_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                           "markterm-app-metrics.py")
HELPER_REL = os.path.relpath(HELPER_PATH)
HELPER = shlex.quote(HELPER_REL if not HELPER_REL.startswith("..")
                     else HELPER_PATH)
REFRESH = "spawn|python3 %s+toast|Leyendo CPU, memoria y red...|20" % HELPER


def write(text):
    os.write(1, text.encode("utf-8"))


def sgr(fg=None, bg=None, bold=False, dim=False):
    codes = []
    if bold:
        codes.append("1")
    if dim:
        codes.append("2")
    if fg:
        codes.append("38;2;%d;%d;%d" % fg)
    if bg:
        codes.append("48;2;%d;%d;%d" % bg)
    return "\x1b[" + (";".join(codes) if codes else "0") + "m"


def paint(text, fg=None, bg=None, bold=False, dim=False):
    return sgr(fg, bg, bold, dim) + text + "\x1b[0m"


def bar(parts, right, right_fg, bg, newline=True):
    """Barra a todo el ancho con segmentos de color y un extremo derecho."""
    width = max(20, WIDTH - 1)
    left = " " + "".join(text for text, _, _ in parts)
    if len(left) + len(right) + 1 > width:
        right = ""
    if len(left) + len(right) + 1 > width:
        write(paint(left[:max(0, width - 1)], TEXT, bg) + "\x1b[0m")
        if newline:
            write("\r\n")
        return
    gap = max(0, width - len(left) - len(right) - 1)
    out = paint(" ", None, bg)
    for text, fg, bold in parts:
        out += paint(text, fg, bg, bold)
    out += paint(" " * gap, None, bg)
    out += paint(right, right_fg, bg, True) if right else paint(" ", None, bg)
    write(out + "\x1b[0m" + ("\r\n" if newline else ""))


def fit(text, width):
    width = max(1, width)
    return text[:width].ljust(width)


def label(text, width):
    return fit(" " + text, width)


def panel(rows):
    """Pinta las filas de un panel en el viewport compartido."""
    for index, row in enumerate(rows):
        if index:
            write("\n")
        for column, colors, payloads in row:
            offset(column)
            style(*colors)
            if isinstance(payloads, str):
                payloads = [payloads]
            for payload in payloads:
                emit(payload)


# --- Cabecera ---------------------------------------------------------------
bar(
    [("markterm", ACCENT, True), ("  STUDIO", TEXT, True),
     ("   /   consola de operaciones", MUTED, False)],
    "v1.0", MUTED, DEEP,
)
bar(
    [("Espacio de trabajo", TEXT, False), ("  /  ", MUTED, False),
     ("Operaciones", ACCENT, True)],
    "EN LINEA", GOOD, SURFACE,
)

# --- Pestañas + sesión, en la misma fila -----------------------------------
offset(LEFT)
style("white", "blue", "bold")
emit("9917;1;Tareas|Ajustes|Estado;Vista general|Preferencias|Diagnóstico;0")
offset(max(LEFT + 2, WIDTH - 17))
style(P["muted"], None, "italic")
emit("9934;90;SESIÓN LOCAL")
reset_offset()

# --- Regla vertical fija: idéntica en las tres secciones -------------------
write("\n")
for _ in range(VIEWPORT):
    write(" " * DIVIDER + paint("│", RULE) + "\x1b[0m\r\n")
write("\x1b[%dA" % VIEWPORT)

# --- Panel 1: Tareas (grupo 1) ---------------------------------------------
emit("9927;1")
panel([
    [(LEFT, (P["accent"], CARD, "bold"),
      "9934;100;" + label("TAREAS  /  seguimiento semanal", LEFT_W)),
     (RIGHT, (P["muted"], CARD, "italic"), "9934;101;" + label("ACCIONES", RIGHT_W))],

    [(LEFT, ("green", None, "bold"), "9928;5;Progreso;30;100"),
     (RIGHT, (P["on_accent"], P["warn"], "bold"), "9925;30;EN CURSO;toast|Sprint en curso|40")],

    [(LEFT, ("white", "#1d4ed8", "bold"),
      ["9919;8;Tarea|E;Web|OK;API|wip;Doc|--",
       "9929;8;toast|Fila seleccionada|40"]),
     (RIGHT, (P["on_accent"], P["accent"], "bold"),
      "9908;6;Registrar avance;meteradd|5|10+badge|30|EN CURSO"
      "+style|70|ink|green|bold+badge|70|AVANCE REGISTRADO"
      "+toast|Avance registrado|40")],

    [(LEFT, ("sky", None, "bold"),
      "9931;9;Nueva tarea;;badge|70|TAREA AÑADIDA+toast|Tarea añadida|40"),
     (RIGHT, (P["on_accent"], P["good"], "bold"),
      "9908;7;Completar hito;meteradd|5|30+badge|30|HITO COMPLETADO"
      "+style|70|ink|green|bold+badge|70|HITO COMPLETADO"
      "+toast|Hito completado|40")],

    [(LEFT, ("amber", None, "bold"),
      ["9916;11;Prioridad;Alta|Media|Baja;1",
       "9929;11;toast|Prioridad actualizada|40"]),
     (RIGHT, (P["on_accent"], P["warn"], "bold"),
      "9908;13;Marcar al día;meter|5|100+badge|30|AL DÍA"
      "+style|70|ink|green|bold+badge|70|TODO AL DÍA"
      "+toast|Todo al día|40")],

    [(LEFT, (P["good"], "emerald", "bold"),
      "9915;12;Modo enfoque;toast|Enfoque activado|40;0"),
     (RIGHT, ("coral", None, "bold"),
      "9908;14;Reiniciar;meter|5|0+badge|30|INICIADO"
      "+style|70|ink|warn|bold+badge|70|REINICIADO"
      "+toast|Progreso reiniciado|40")],
])

# --- Panel 2: Ajustes (grupo 2) --------------------------------------------
write("\x1b[%dA" % (VIEWPORT - 1))
emit("9927;2")
panel([
    [(LEFT, ("violet", CARD, "bold"),
      "9934;102;" + label("AJUSTES  /  preferencias", LEFT_W)),
     (RIGHT, (P["muted"], CARD, "italic"), "9934;103;" + label("ATAJOS", RIGHT_W))],

    [(LEFT, ("violet", None, "bold"), "9920;21;Volumen;60;100"),
     (RIGHT, ("amber", None, "bold"),
      ["9916;23;Tema;Auto|Claro|Oscuro;0",
       "9929;23;theme|sel+badge|27|APLICADO+style|70|ink|green|bold"
       "+badge|70|TEMA APLICADO+toast|Tema aplicado|40"])],

    [(LEFT, ("violet", None, "bold"), "9920;22;Brillo;75;100"),
     (RIGHT, (P["on_accent"], P["warn"], "bold"),
      "9925;27;SIN CAMBIOS;toast|Aún sin guardar|40")],

    [(LEFT, ("magenta", None, "bold"),
      ["9923;24;Pequeño|Mediano|Grande;1",
       "9929;24;toast|Tamaño actualizado|40"]),
     (RIGHT, (P["on_accent"], P["good"], "bold"),
      "9908;28;Guardar cambios;badge|27|GUARDADO"
      "+style|70|ink|green|bold+badge|70|GUARDADO"
      "+toast|Cambios guardados|50")],

    [(LEFT, (P["good"], None, "bold"),
      "9915;25;Notificaciones;toast|Notificaciones actualizadas|40;1"),
     (RIGHT, (P["on_accent"], "blue", "bold"),
      "9908;29;Tema oscuro;theme|2+badge|27|OSCURO"
      "+style|70|ink|blue|bold+badge|70|TEMA OSCURO"
      "+toast|Tema oscuro|40")],

    [(LEFT, (P["good"], None, "bold"),
      "9915;26;Sonido;toast|Sonido actualizado|40;1"),
     (RIGHT, (P["on_accent"], P["accent"], "bold"),
      "9908;31;Tema automático;theme|0+badge|27|AUTO"
      "+style|70|ink|green|bold+badge|70|TEMA AUTO"
      "+toast|Tema automático|40")],
])

# --- Panel 3: Estado (grupo 3) ---------------------------------------------
write("\x1b[%dA" % (VIEWPORT - 1))
emit("9927;3")
panel([
    [(LEFT, ("cyan", CARD, "bold"),
      "9934;104;" + label("ESTADO  /  diagnóstico", LEFT_W)),
     (RIGHT, (P["muted"], CARD, "italic"), "9934;105;" + label("ACCIONES", RIGHT_W))],

    [(LEFT, (P["accent"], None, "bold"),
      "9936;51;CPU;18,24,31,28,42,38,52,47,61,58,66,54;100"),
     (RIGHT, (P["on_accent"], P["good"], "bold"),
      "9925;44;EN VIVO;toast|Historial de CPU activo|40")],

    [(LEFT, ("blue", None, "bold"), "9928;42;MEM;61;100"),
     (RIGHT, (P["on_accent"], P["accent"], "bold"),
      "9908;46;Refrescar;%s" % REFRESH)],

    [(LEFT, ("pink", None, "bold"), "9928;43;RED;18;100"),
     (RIGHT, (P["on_accent"], P["warn"], "bold"),
      "9908;47;Simular carga;sparkpush|51|88+meter|43|72+badge|44|CARGA ALTA"
      "+style|70|ink|warn|bold+badge|70|CARGA ALTA"
      "+toast|Carga simulada|50")],

    [(LEFT, ("white", "#1d4ed8", "bold"),
      ["9919;45;Serv|Est;API|OK;WEB|OK;DB|slow",
       "9929;45;toast|Servicio seleccionado|40"]),
     (RIGHT, ("amber", None, "bold"),
      ["9916;48;Vista;General|Servicios|Redes;0",
       "9929;48;toast|Vista cambiada|40"])],

    [(LEFT, (P["muted"], None, "italic"),
      "9934;50;" + label("Pulsa Refrescar para leer el sistema.", LEFT_W)),
     (RIGHT, (P["on_accent"], P["good"], "bold"),
      "9908;49;Restablecer;sparkset|51|18,24,31,28,42,38,52,47,61,58,66,54"
      "+meter|42|40+meter|43|10"
      "+badge|44|AL INICIAR+style|70|ink|green|bold+badge|70|RESTABLECIDO"
      "+toast|Métricas restablecidas|50")],
])

# --- Pie + chip de estado global -------------------------------------------
write("\r\n")
bar(
    [(" " * 20 + "F6: foco  |  F12: ratón  |  Ctrl+C: salir", MUTED, False)],
    "markterm studio", ACCENT, SURFACE, newline=False,
)
write("\r")
emit("9927;0")
offset(2)
style(P["on_accent"], P["good"], "bold")
emit("9925;70;LISTO;toast|Studio listo|40")
reset_offset()
reset_style()
write("\r\n")
