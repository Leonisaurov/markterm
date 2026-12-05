#!/usr/bin/env python3
"""Demo interactiva de <image> con tres videos y controles.

No necesita Pillow ni un archivo externo: genera tres PPM y los registra
como elementos. Ejecutar dentro de markterm:
  ./markterm python3 scripts/markterm-demo-video.py
"""
import math
import os
import pathlib
import tempfile

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, reset_style, style


def base_gradient(width, height, kind):
    """Genera un PPM RGB con un degradado horizontal distinto por video."""
    pixels = bytearray(width * height * 3)
    for y in range(height):
        for x in range(width):
            t = x / max(1, width - 1)
            if kind == "aurora":
                r = int(18 + 38 * t)
                g = int(28 + 150 * t)
                b = int(58 + 170 * t)
            elif kind == "ocean":
                r = int(6 + 22 * t)
                g = int(30 + 105 * t)
                b = int(70 + 145 * t)
            else:
                r = int(40 + 60 * t)
                g = int(60 + 120 * t)
                b = int(200 - 100 * t)
            i = (y * width + x) * 3
            pixels[i:i + 3] = bytes((r, g, b))
    return bytes(pixels)


def paint(width, height, kind):
    """Diferencias por video: aurora = disco + anillo; ocean = ondas;
    dune = franjas horizontales."""
    pixels = bytearray(base_gradient(width, height, kind))
    if kind == "aurora":
        cx, cy = width * 0.68, height * 0.42
        radius = max(2.0, height * 0.28)
        for y in range(height):
            for x in range(width):
                i = (y * width + x) * 3
                dx, dy = x - cx, y - cy
                d2 = dx * dx + dy * dy
                if d2 <= radius * radius:
                    pixels[i:i + 3] = bytes((255, 190, 90))
                elif d2 <= (radius * 1.25) ** 2:
                    pixels[i:i + 3] = bytes((150, 220, 255))
    elif kind == "ocean":
        for y in range(height):
            if abs(math.sin(y * 0.9)) > 0.9:
                for x in range(width):
                    i = (y * width + x) * 3
                    pixels[i:i + 3] = bytes((200, 240, 250))
    else:
        colors = ((255, 120, 120), (120, 200, 255),
                  (180, 255, 180), (255, 255, 120))
        for y in range(height):
            color = colors[(y * 7) % len(colors)]
            for x in range(width):
                i = (y * width + x) * 3
                pixels[i:i + 3] = bytes(color)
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
    kinds = ("aurora", "ocean", "dune")
    paths = []
    for i, kind in enumerate(kinds):
        path = cache / ("demo-video-%d.ppm" % i)
        write_ppm(path, width, height, paint(width, height, kind))
        paths.append(str(path))

    P = THEMES["aurora"]
    os.write(1, b"\n")
    emit("9937;90;Video;%s" % paths[0])
    os.write(1, b"\n" * (height // 2))

    style(P["on_accent"], P["accent"], "bold")
    bodies = {
        91: "videopath|0|%s+video|0+imageload|90|%s" % (paths[0], paths[0]),
        92: "videopath|1|%s+video|1+imageload|90|%s" % (paths[1], paths[1]),
        93: "videopath|2|%s+video|2+imageload|90|%s" % (paths[2], paths[2]),
        94: "videopause",
        95: "videaprev",
        96: "videanext",
        97: "graphtoggle",
    }
    labels = {91: "V1", 92: "V2", 93: "V3",
              94: "Pausa", 95: "Retro", 96: "Adelante", 97: "Modo"}
    for ident in sorted(bodies):
        emit("9908;%d;%s;%s" % (ident, labels[ident], bodies[ident]))
        os.write(1, b"\n")

    reset_style()
    print("VideoView: pulsa V1 u V2 para cambiar de video; Pausa alterna; "
          "Retro/Adelante mueven el video activo. Modo para kitty/unicode.",
          flush=True)


if __name__ == "__main__":
    main()
