#!/usr/bin/env python3
"""Muestra una imagen dentro de markterm como un elemento <image>.

La imagen se convierte a PPM RGB y markterm la dibuja con medios bloques
Unicode (dos píxeles por celda) usando color verdadero. PNG/JPEG requieren
Pillow; PPM/P6 funciona solo con la biblioteca estándar.
"""
import os
import pathlib
import sys
import tempfile

from markterm_osc import emit, require_markterm


def token_at(data, i):
    n = len(data)
    while i < n:
        if data[i] in b" \t\r\n":
            i += 1
        elif data[i] == ord("#"):
            while i < n and data[i] not in b"\r\n":
                i += 1
        else:
            break
    start = i
    while i < n and data[i] not in b" \t\r\n":
        i += 1
    if i == start:
        raise ValueError("cabecera PPM incompleta")
    return data[start:i], i


def read_ppm(path):
    data = pathlib.Path(path).read_bytes()
    if not data.startswith(b"P6"):
        raise ValueError("no es PPM P6")
    i = 2
    width_b, i = token_at(data, i)
    height_b, i = token_at(data, i)
    max_b, i = token_at(data, i)
    width = int(width_b)
    height = int(height_b)
    if int(max_b) != 255 or width <= 0 or height <= 0:
        raise ValueError("PPM no soportado")
    # El raster empieza tras el separador que sigue a maxval. Si es CRLF,
    # consume también el LF para no perder el primer píxel.
    if i < len(data) and data[i] == 13 and i + 1 < len(data) and data[i + 1] == 10:
        i += 2
    elif i < len(data) and data[i] in b" \t\r\n":
        i += 1
    size = width * height * 3
    if len(data) - i < size:
        raise ValueError("PPM truncado")
    return width, height, data[i:i + size]


def read_image(path):
    try:
        return read_ppm(path)
    except (ValueError, OSError):
        pass
    try:
        from PIL import Image
    except ImportError:
        raise SystemExit("PNG/JPEG requiere Pillow: python3 -m pip install pillow")
    with Image.open(path) as im:
        im = im.convert("RGB")
        return im.width, im.height, im.tobytes()


def resample(width, height, pixels, target_w, target_h):
    out = bytearray(target_w * target_h * 3)
    for y in range(target_h):
        sy = min(height - 1, y * height // target_h)
        src_row = sy * width * 3
        dst_row = y * target_w * 3
        for x in range(target_w):
            sx = min(width - 1, x * width // target_w)
            si = src_row + sx * 3
            di = dst_row + x * 3
            out[di:di + 3] = pixels[si:si + 3]
    return bytes(out)


def fit(width, height, pixels, cols, rows):
    box_w = max(1, cols)
    box_h = max(2, rows * 2)
    scale = min(box_w / width, box_h / height)
    target_w = max(1, int(width * scale))
    target_h = max(1, int(height * scale))
    if target_h < box_h and target_h % 2:
        target_h += 1
    elif target_h % 2:
        target_h -= 1
    target_h = max(2, min(target_h, box_h))
    target_w = max(1, min(target_w, box_w))
    return target_w, target_h, resample(width, height, pixels, target_w, target_h)


def main():
    if len(sys.argv) < 3:
        raise SystemExit(
            "uso: markterm-image.py <id> <archivo> [columnas] [filas] [etiqueta]")
    require_markterm()
    element_id = int(sys.argv[1])
    path = sys.argv[2]
    width, height, pixels = read_image(path)

    try:
        term_cols, term_rows = os.get_terminal_size(1)
    except OSError:
        term_cols, term_rows = 80, 24
    cols = int(sys.argv[3]) if len(sys.argv) > 3 else min(60, max(8, term_cols - 2))
    if len(sys.argv) > 4:
        rows = int(sys.argv[4])
    else:
        rows = max(1, (cols * height + width - 1) // width // 2)
        rows = min(rows, max(2, term_rows - 4))

    label = sys.argv[5] if len(sys.argv) > 5 else pathlib.Path(path).stem
    label = label.replace(";", ":")

    target_w, target_h, target = fit(width, height, pixels, cols, rows)
    rows = (target_h + 1) // 2

    cache = pathlib.Path(tempfile.gettempdir()) / "markterm-images"
    cache.mkdir(mode=0o700, parents=True, exist_ok=True)
    ppm = cache / ("image-%d-%d.ppm" % (os.getpid(), element_id))
    tmp = ppm.with_suffix(".tmp")
    tmp.write_bytes(b"P6\n%d %d\n255\n" % (target_w, target_h) + target)
    os.replace(tmp, ppm)

    if ";" in str(ppm):
        raise SystemExit("la ruta temporal contiene ';' y no puede ir en la OSC")

    os.write(1, b"\n")
    emit("9937;%d;%s;%s" % (element_id, label, ppm))
    os.write(1, b"\n" * (rows + 1))
    print("Imagen: %s (%dx%d celdas)" % (label, target_w, rows), flush=True)


if __name__ == "__main__":
    main()
