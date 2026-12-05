#!/usr/bin/env python3
"""Demo interactiva de <image>: dos imágenes y botones para cambiarlas.

No necesita Pillow ni un archivo externo: genera dos PPM y los registra como
elementos. Ejecutar dentro de markterm:
  ./markterm python3 scripts/markterm-demo-image.py
"""
import os
import pathlib
import tempfile

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, reset_style, style


def gradient(width, height, kind):
    """Genera un PPM RGB con una paleta y un disco de luz."""
    pixels = bytearray(width * height * 3)
    cx, cy = width * 0.68, height * 0.42
    radius = max(2.0, height * 0.28)
    for y in range(height):
        for x in range(width):
            t = x / max(1, width - 1)
            if kind == "aurora":
                r = int(18 + 38 * t)
                g = int(28 + 150 * t)
                b = int(58 + 170 * t)
                sun = (255, 190, 90)
            else:
                r = int(6 + 22 * t)
                g = int(30 + 105 * t)
                b = int(70 + 145 * t)
                sun = (120, 235, 220)
            dx, dy = x - cx, y - cy
            if dx * dx + dy * dy <= radius * radius:
                r, g, b = sun
            i = (y * width + x) * 3
            pixels[i:i + 3] = bytes((r, g, b))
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
    write_ppm(aurora, width, height, gradient(width, height, "aurora"))
    write_ppm(ocean, width, height, gradient(width, height, "ocean"))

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

    reset_style()
    print("ImageView: pulsa Aurora u Oceano para cambiar la imagen.", flush=True)


if __name__ == "__main__":
    main()
