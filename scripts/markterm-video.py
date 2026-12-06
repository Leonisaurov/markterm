#!/usr/bin/env python3
"""VideoView real: reproduce un archivo de vídeo dentro de markterm.

  python3 scripts/markterm-video.py video.mp4
  python3 scripts/markterm-video.py 99 video.mp4 --cols 48 --rows 12 --fps 12

El script solo registra el clip y monta los controles; termina enseguida.
markterm arranca ffmpeg, decodifica los frames y los pinta (kitty nativo si el
host lo soporta, medios bloques Unicode si no). No hay que dejar ningún
proceso vivo ni pulsar Ctrl-C: pausa, seek y cambio de modo son botones.
"""
import argparse
import os
import pathlib
import shutil

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, offset, reset_offset, reset_style, style


def terminal_size():
    try:
        return os.get_terminal_size(1)
    except OSError:
        return os.terminal_size((80, 24))


def video_layout():
    """Tamaño 16:9 del stage que cabe sin tapar los controles."""
    cols, rows = terminal_size()
    pixel_h = max(4, min((rows - 8) * 2, 56))
    pixel_w = min(max(4, cols - 4), pixel_h * 16 // 9)
    pixel_h = pixel_w * 9 // 16
    if pixel_h % 2:
        pixel_h += 1
    return max(4, pixel_w), max(4, pixel_h)


def main():
    parser = argparse.ArgumentParser(description="VideoView para markterm")
    parser.add_argument("id", nargs="?", type=int, default=90)
    parser.add_argument("path", help="archivo de vídeo (mp4, mkv, webm...)")
    parser.add_argument("--cols", type=int, default=0,
                        help="ancho del stage en celdas (0 = automático)")
    parser.add_argument("--rows", type=int, default=0,
                        help="alto del stage en filas (0 = automático)")
    parser.add_argument("--fps", type=int, default=12,
                        help="frames por segundo de reproducción")
    args = parser.parse_args()

    require_markterm()
    source = pathlib.Path(args.path).expanduser()
    if not source.is_file():
        raise SystemExit("VideoView: no existe el archivo %s" % source)
    for tool in ("ffmpeg", "ffprobe"):
        if shutil.which(tool) is None:
            raise SystemExit("VideoView necesita %s en el PATH" % tool)

    cols, rows = terminal_size()
    if args.cols > 0 and args.rows > 0:
        width, height = args.cols, args.rows * 2
    else:
        width, height = video_layout()
        if args.cols > 0:
            width = min(args.cols, max(4, cols - 4))
            height = width * 9 // 16
        if args.rows > 0:
            height = args.rows * 2
            width = height * 16 // 9
        width = max(4, min(width, max(4, cols - 4)))
        height = max(4, min(height, max(4, (rows - 8) * 2)))
        height += height % 2
    stage = args.id
    bar = args.id + 1
    status = args.id + 2
    left = max(1, (cols - min(width, 58)) // 2)

    name = source.stem.upper()
    P = THEMES["aurora"]

    # Cierra los elementos de una ejecución anterior con los mismos ids; si
    # no, las etiquetas y el stage se quedan anclados en las filas viejas.
    for element_id in (stage, bar, status, args.id + 10, args.id + 11,
                       args.id + 12, args.id + 13, args.id + 20,
                       args.id + 21):
        emit("9929;close|%d" % element_id)

    offset(left)
    style(P["accent"], None, "bold")
    emit("9934;%d;%s" % (args.id + 21, name))
    os.write(1, b"\n")
    style(P["text"], None, "bold")
    emit("9934;%d;cargando..." % status)
    os.write(1, b"\n")
    style(P["accent"], None, "bold")
    emit("9934;%d;" % bar)
    os.write(1, b"\n")
    reset_style()

    # El motor decodifica el archivo; el <image> del stage se crea aquí.
    emit("9929;videoset|0|%s|%d|%d|%d|%s"
         % (source, args.fps, width, height // 2, name))
    emit("9929;videostage|%d|%d|%d" % (stage, bar, status))
    os.write(1, b"\n" * (height // 2))

    style(P["accent"], None, "bold")
    x = left
    for index, (label, body) in enumerate((
            ("Pausa", "videopause"), ("-5s", "videoseek|-60"),
            ("+5s", "videoseek|60"), ("Modo", "graphtoggle"))):
        offset(x)
        emit("9908;%d;%s;%s" % (args.id + 10 + index, label, body))
        x += len(label) + 5
    reset_offset()
    reset_style()
    os.write(1, b"\n")

    style(P["muted"], None, "dim")
    offset(left)
    hint = "pausa, seek y kitty↔unicode desde los botones"
    if left + len(hint) > cols:
        hint = "usa los botones de abajo"
    emit("9934;%d;%s" % (args.id + 20, hint))
    reset_style()
    reset_offset()
    emit("9929;video|0")
    os.write(1, b"\n")


if __name__ == "__main__":
    main()
