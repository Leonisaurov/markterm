"""Paleta y estilos para los elementos de markterm.

Los colores aceptan nombres (sky, green, amber, ink, ...) o hexadecimal
`#rrggbb`. Los atributos son una lista separada por comas: bold, dim,
italic, underline, blink, reverse, strike o none.

Ejemplo:
    style("sky", "#0f172a", "bold")
    style_element(42, "green", bg="ink", attrs="bold")
"""

from markterm_osc import emit

# Colores con nombre que entiende el bridge (OSC 9932/9933).
COLORS = (
    "black", "slate", "gray", "silver", "white", "navy", "red", "crimson",
    "coral", "orange", "amber", "gold", "yellow", "lime", "green", "emerald",
    "teal", "cyan", "sky", "blue", "indigo", "violet", "purple", "magenta",
    "pink", "ink",
)

# Conjuntos de color pensados para que las demos se lean bien juntas.
THEMES = {
    "aurora": {
        "accent": "sky", "accent_dim": "blue", "good": "green",
        "warn": "amber", "bad": "coral", "muted": "slate",
        "surface": "#0f172a", "on_accent": "ink", "text": "silver",
    },
    "citrus": {
        "accent": "lime", "accent_dim": "emerald", "good": "green",
        "warn": "yellow", "bad": "red", "muted": "gray",
        "surface": "#1c1917", "on_accent": "ink", "text": "silver",
    },
    "orchid": {
        "accent": "violet", "accent_dim": "purple", "good": "teal",
        "warn": "gold", "bad": "pink", "muted": "slate",
        "surface": "#1e1b4b", "on_accent": "white", "text": "silver",
    },
}


def _field(value):
    return value if value is not None else "-"


def style_payload(fg=None, bg=None, attrs=None):
    """Payload OSC para el estilo de los elementos que se registren después."""
    return "9932;%s;%s;%s" % (_field(fg), _field(bg), _field(attrs))


def style_element_payload(element_id, fg=None, bg=None, attrs=None):
    """Payload OSC para cambiar el estilo de un elemento ya creado."""
    return "9933;%d;%s;%s;%s" % (element_id, _field(fg), _field(bg), _field(attrs))


def style(fg=None, bg=None, attrs=None):
    """Aplica el estilo pendiente a los elementos registrados a continuación."""
    emit(style_payload(fg, bg, attrs))


def style_element(element_id, fg=None, bg=None, attrs=None):
    """Cambia el estilo de un elemento por id (0 = toast activo)."""
    emit(style_element_payload(element_id, fg, bg, attrs))


def reset_style():
    """Vuelve a los colores del tema para los elementos posteriores."""
    emit("9932;reset")


def offset(column):
    """Coloca los elementos que se registren después en esa columna."""
    emit("9935;%d" % max(0, int(column)))


def reset_offset():
    """Vuelve a la columna 0 para los elementos posteriores."""
    emit("9935;0")
