#!/usr/bin/env python3
"""VideoView: tres clips animados que se reproducen de verdad.

El script genera los frames (PPM) de tres videos cortos y registra el clip en
el motor. A partir de ahí reproduce markterm: vt_tick avanza los frames y los
botones (pausa, seek, cambio de clip, kitty/unicode) actúan sobre el
reproductor, sin ningún proceso escuchando.

  ./markterm python3 scripts/markterm-demo-video.py

Cada clip dura 4 s a 12 fps y se repite en bucle.
"""
import math
import os
import pathlib
import tempfile

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, offset, reset_offset, reset_style, style

FPS = 12
FRAMES = 48
HEADER_ID = 93
STATUS_ID = 92
BAR_ID = 94
HINT_ID = 95
STAGE_ID = 90


def gradient(pixels, width, height, top, bottom):
    """Pinta un degradado vertical (color arriba -> color abajo)."""
    for y in range(height):
        t = y / max(1, height - 1)
        r = int(top[0] + (bottom[0] - top[0]) * t)
        g = int(top[1] + (bottom[1] - top[1]) * t)
        b = int(top[2] + (bottom[2] - top[2]) * t)
        row = bytes((r, g, b)) * width
        pixels[y * width * 3:(y + 1) * width * 3] = row


def blend(dst, offset, color, amount):
    amount = 0.0 if amount < 0 else 1.0 if amount > 1 else amount
    dst[offset] = int(dst[offset] + (color[0] - dst[offset]) * amount)
    dst[offset + 1] = int(dst[offset + 1] + (color[1] - dst[offset + 1]) * amount)
    dst[offset + 2] = int(dst[offset + 2] + (color[2] - dst[offset + 2]) * amount)


def aurora(pixels, width, height, frame):
    """Noche polar: estrellas parpadeando y dos cintas de aurora."""
    gradient(pixels, width, height, (8, 14, 36), (4, 26, 44))
    phase = frame / FRAMES
    for x in range(width):
        for band, (base, amp, freq, speed, color) in enumerate((
                (0.26, 0.13, 0.19, 0.30, (80, 255, 170)),
                (0.38, 0.10, 0.13, 0.18, (120, 160, 255)))):
            cy = height * (base + amp * math.sin(x * freq + phase * speed * 6.0 + band))
            for y in range(height):
                d = abs(y - cy)
                if d < height * 0.22:
                    blend(pixels, (y * width + x) * 3, color,
                          0.55 * (1.0 - d / (height * 0.22)))
    for y in range(height):
        for x in range(width):
            seed = (x * 73856093 ^ y * 19349663) & 0xffff
            if seed % 61 == 0:
                twinkle = 0.5 + 0.5 * math.sin(frame * 0.45 + (seed % 23))
                blend(pixels, (y * width + x) * 3, (235, 245, 255),
                      0.35 + 0.65 * twinkle)
    for y in range(int(height * 0.90), height):
        for x in range(width):
            blend(pixels, (y * width + x) * 3, (2, 8, 18), 0.85)


def ocean(pixels, width, height, frame):
    """Mar al atardecer: sol, horizonte y olas que avanzan."""
    horizon = int(height * 0.52)
    gradient(pixels, width, height, (30, 40, 92), (250, 150, 90))
    sy = int(height * 0.40 + height * 0.06 * math.sin(frame / FRAMES * 6.28))
    sx = int(width * 0.68)
    radius = max(2, int(height * 0.11))
    for y in range(height):
        for x in range(width):
            if y >= horizon:
                depth = (y - horizon) / max(1, height - horizon)
                wave = math.sin(x * 0.28 + frame * 0.45 + y * 0.9)
                r = int(8 + 20 * depth + 12 * wave)
                g = int(45 + 55 * depth + 18 * wave)
                b = int(95 + 70 * depth + 25 * wave)
                if depth < 0.12:
                    r, g, b = int(r + 90 * (1 - depth / 0.12)), int(g + 40), b
                i = (y * width + x) * 3
                pixels[i:i + 3] = bytes((max(0, min(255, r)),
                                         max(0, min(255, g)),
                                         max(0, min(255, b))))
                continue
            d = math.hypot(x - sx, y - sy)
            if d < radius:
                pixels[(y * width + x) * 3:(y * width + x) * 3 + 3] = bytes((255, 224, 150))
            elif d < radius * 1.8:
                blend(pixels, (y * width + x) * 3, (255, 170, 90),
                      0.5 * (1 - (d - radius) / (radius * 0.8)))
    for y in range(horizon, min(height, horizon + 5)):
        for x in range(width):
            if (x * 7 + y * 13 + frame * 3) % 41 == 0:
                blend(pixels, (y * width + x) * 3, (255, 235, 200),
                      0.6 * (1 - (y - horizon) / 5.0))


def dune(pixels, width, height, frame):
    """Desierto: sol bajo, cielo cálido y dunas en tres capas."""
    gradient(pixels, width, height, (54, 28, 74), (255, 160, 96))
    sx, sy = int(width * 0.70), int(height * 0.42)
    radius = max(2, int(height * 0.15))
    for y in range(height):
        for x in range(width):
            d = math.hypot(x - sx, (y - sy) * 1.6)
            if d < radius:
                pixels[(y * width + x) * 3:(y * width + x) * 3 + 3] = bytes((255, 205, 130))
            elif d < radius * 1.6:
                blend(pixels, (y * width + x) * 3, (255, 170, 110),
                      0.45 * (1 - (d - radius) / (radius * 0.6)))
    layers = (
        (0.58, 0.060, 0.055, 0.030, (146, 72, 62)),
        (0.70, 0.050, 0.085, -0.045, (188, 98, 70)),
        (0.83, 0.040, 0.120, 0.060, (232, 138, 86)),
    )
    for y in range(height):
        for x in range(width):
            for base, amp, freq, speed, color in layers:
                top = height * (base + amp * math.sin(x * freq + frame * speed + base * 9))
                if y >= top:
                    deep = (y - top) / max(1, height - top)
                    shaded = tuple(int(c * (0.82 + 0.32 * min(1.0, deep))) for c in color)
                    pixels[(y * width + x) * 3:(y * width + x) * 3 + 3] = bytes(shaded)
                    if y - top < 1.2:
                        blend(pixels, (y * width + x) * 3, (255, 214, 170), 0.30)


CLIPS = (
    ("aurora", aurora, "AURORA"),
    ("ocean", ocean, "OCEAN"),
    ("dune", dune, "DUNE"),
)


def write_ppm(path, width, height, pixels):
    tmp = path.with_suffix(".tmp")
    tmp.write_bytes(b"P6\n%d %d\n255\n" % (width, height) + bytes(pixels))
    os.replace(tmp, path)


def terminal_size():
    try:
        cols, rows = os.get_terminal_size(1)
    except OSError:
        cols, rows = 80, 24
    if cols < 60 or rows < 18:
        raise SystemExit("el demo necesita al menos 60x18; usa una ventana mayor")
    return cols, rows


def generate(cache, width, height):
    """Escribe los frames de los tres clips y devuelve su carpeta."""
    for name, painter, _ in CLIPS:
        for frame in range(FRAMES):
            pixels = bytearray(width * height * 3)
            painter(pixels, width, height, frame)
            write_ppm(cache / ("%s-%04d.ppm" % (name, frame)), width, height, pixels)
    return cache


def main():
    require_markterm()
    term_cols, term_rows = terminal_size()
    # 8 filas de interfaz: cabecera, regla, estado, barra, 2 filas de
    # botones, pista y la línea final que devuelve el prompt.
    pixel_rows = (term_rows - 8) * 2
    pixel_rows = max(16, min(pixel_rows, 56))
    width = min(term_cols - 4, pixel_rows * 16 // 9)
    width = max(24, width)
    height = width * 9 // 16
    height += height % 2

    cache = (pathlib.Path(tempfile.gettempdir()) / "markterm-images" /
             ("videoview-%dx%d" % (width, height)))
    cache.mkdir(mode=0o700, parents=True, exist_ok=True)
    for stale in cache.glob("*.ppm"):
        stale.unlink()
    generate(cache, width, height)

    P = THEMES["aurora"]
    # Centrado óptico: la fila de transporte (58 columnas) es la más ancha
    # cuando la terminal es pequeña.
    left = max(1, (term_cols - max(width, 58)) // 2)
    first = cache / ("%s-%04d.ppm" % (CLIPS[0][0], 0))
    offset(left)
    style(P["accent"], None, "bold")
    emit("9934;%d;markterm.tv  ·  VIDEOVIEW  ·  3 CLIPS  ·  %d FPS"
         % (HEADER_ID, FPS))
    os.write(1, b"\n")
    style(P["accent_dim"], None, "bold")
    emit("9903")
    os.write(1, b"\n")
    style(P["text"], None, "bold")
    emit("9934;%d;%s" % (STATUS_ID, CLIPS[0][2]))
    os.write(1, b"\n")
    reset_style()

    offset(left)
    emit("9937;%d;VideoView;%s" % (STAGE_ID, first))
    os.write(1, b"\n" * (height // 2))

    style(P["accent"], None, "bold")
    offset(left)
    emit("9934;%d;" % BAR_ID)
    os.write(1, b"\n")
    style(P["accent"], P["surface"], "bold")

    # Fila de transporte: ids 80..85.
    transport = (
        ("<<", "videoprev"),
        ("-5s", "videoseek|-60"),
        ("Pausa", "videopause"),
        ("+5s", "videoseek|60"),
        (">>", "videonext"),
        ("Modo", "graphtoggle"),
    )
    x = left
    for index, (label, body) in enumerate(transport):
        offset(x)
        emit("9908;%d;%s;%s" % (80 + index, label, body))
        x += len(label) + 7
    reset_offset()
    os.write(1, b"\n")

    # Fila de clips: ids 101..103.
    x = left
    for index, (_, _, title) in enumerate(CLIPS):
        style(P["accent_dim"], None, "bold")
        offset(x)
        emit("9908;%d;%d %s;video|%d" % (101 + index, index + 1, title, index))
        x += len(title) + 3 + 5
    reset_offset()
    os.write(1, b"\n")

    style(P["muted"], None, "dim")
    offset(left)
    emit("9934;%d;clic en un botón; las flechas y Enter también funcionan con F6"
         % HINT_ID)
    reset_style()
    reset_offset()

    # Registrar los clips y enlazar el reproductor con la interfaz.
    for index, (name, _, _) in enumerate(CLIPS):
        emit("9929;videoset|%d|%s|%s|%d|%d" % (index, cache, name, FRAMES, FPS))
    emit("9929;videostage|%d|%d|%d" % (STAGE_ID, BAR_ID, STATUS_ID))
    emit("9929;video|0")
    os.write(1, b"\n")


if __name__ == "__main__":
    main()
