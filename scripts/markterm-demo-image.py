#!/usr/bin/env python3
"""Demo interactiva de <image>: dos imágenes y botones para cambiarlas.

No necesita Pillow ni un archivo externo: genera dos PPM y los registra como
elementos. Ejecutar dentro de markterm:
  ./markterm python3 scripts/markterm-demo-image.py
"""
import math
import os
import pathlib
import tempfile

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, reset_style, style


def base_gradient(width, height, kind):
    """Genera un PPM RGB con un degradado horizontal."""
    pixels = bytearray(width * height * 3)
    for y in range(height):
        for x in range(width):
            t = x / max(1, width - 1)
            if kind == "aurora":
                r = int(18 + 38 * t)
                g = int(28 + 150 * t)
                b = int(58 + 170 * t)
            else:
                r = int(6 + 22 * t)
                g = int(30 + 105 * t)
                b = int(70 + 145 * t)
            i = (y * width + x) * 3
            pixels[i:i + 3] = bytes((r, g, b))
    return bytes(pixels)


def paint(width, height, kind):
    """Rastros distintos: aurora = disco + anillo + estrellas (la más
    detallada); ocean = ondas horizontales."""
    pixels = bytearray(base_gradient(width, height, kind))
    cx, cy = width * 0.68, height * 0.42
    radius = max(2.0, height * 0.28)
    for y in range(height):
        for x in range(width):
            i = (y * width + x) * 3
            if kind == "aurora":
                dx, dy = x - cx, y - cy
                d2 = dx * dx + dy * dy
                if d2 <= radius * radius:
                    pixels[i:i + 3] = bytes((255, 190, 90))
                elif d2 <= (radius * 1.25) ** 2:
                    pixels[i:i + 3] = bytes((150, 220, 255))
    if kind != "aurora":
        # ondas horizontales: filas en las que la onda toca su cima
        for y in range(height):
            if abs(math.sin(y * 0.9)) > 0.9:
                for x in range(width):
                    i = (y * width + x) * 3
                    pixels[i:i + 3] = bytes((200, 240, 250))
    if kind == "aurora":
        for sx, sy in ((6, 4), (40, 9), (14, 13), (36, 2), (44, 15)):
            if sx < width and sy < height:
                i = (sy * width + sx) * 3
                pixels[i:i + 3] = bytes((255, 255, 255))
    return bytes(pixels)


def write_ppm(path, width, height, pixels):
    tmp = path.with_suffix(".tmp")
    tmp.write_bytes(b"P6\n%d %d\n255\n" % (width, height) + pixels)
    os.replace(tmp, path)


def main():
    require_markterm()
    width, height = 48, 18
    cache = pathlib.Path(tempfile.gettempdir()) / "markterm-images"
    cache.mkdir(mode=0o700, parents=True, exist_ok=True)
    aurora = cache / "demo-aurora.ppm"
    ocean = cache / "demo-ocean.ppm"
    write_ppm(aurora, width, height, paint(width, height, "aurora"))
    write_ppm(ocean, width, height, paint(width, height, "ocean"))

    P = THEMES["aurora"]
    os.write(1, b"\n")
    emit("9937;90;Aurora;%s" % aurora)
    os.write(1, b"\n" * (height // 2))

    style(P["on_accent"], P["accent"], "bold")
    emit("9908;91;Aurora;imageload|90|%s" % aurora)
    os.write(1, b"\n")
    style(P["on_accent"], P["good"], "bold")
    emit("9908;92;Oceano;imageload|90|%s" % ocean)
    os.write(1, b"\n")
    style(P["on_accent"], P["accent"], "bold")
    emit("9908;93;Modo;graphtoggle")
    os.write(1, b"\n")

    reset_style()
    print("ImageView: pulsa Aurora u Oceano; pulsa Modo para kitty/unicode.",
          flush=True)


if __name__ == "__main__":
    main()
