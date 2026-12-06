#!/usr/bin/env python3
"""VideoView: tres vídeos reales que se reproducen dentro de markterm.

Uso normal: el script termina y el prompt sigue disponible debajo del vídeo.

  ./markterm
  $ python3 scripts/markterm-demo-video.py [clip1.mp4 clip2.mp4 clip3.mp4]

También se puede lanzar como comando envuelto; en ese caso no hay shell
debajo y la vista queda viva hasta pulsar q (no Ctrl-C).

  ./markterm python3 scripts/markterm-demo-video.py [clips...]

El script genera tres clips MP4 con ffmpeg (o usa los que le pases), registra
los clips en el motor y termina. markterm decodifica y reproduce; la pausa,
el seek, el cambio de clip y kitty↔unicode son botones, sin procesos vivos
escuchando ni Ctrl-C.
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

from markterm_osc import emit, require_markterm
from markterm_style import THEMES, offset, reset_offset, reset_style, style

FPS = 12
SECONDS = 4
CACHE_VERSION = 2  # sube al cambiar los filtros para no reutilizar MP4 viejos
HEADER_ID = 93
STATUS_ID = 92
BAR_ID = 94
HINT_ID = 95
STAGE_ID = 90
SEP_ID = 96

CLIPS = (
    ("aurora", "AURORA",
     "gradients=s={w}x{h}:c0=0x06132e:c1=0x12c89a:speed=0.10"),
    ("ocean", "OCEAN",
     "color=c=black:s={w}x{h}:r={fps},"
     "geq=r=45+30*sin(X/10+T*2):g=110+50*sin(Y/8-T*3):"
     "b=175+65*sin((X+Y)/14+T*2)"),
    ("dune", "DUNE",
     "color=c=black:s={w}x{h}:r={fps},"
     "geq=r=200+40*sin(X/18+T):g=125+35*sin(Y/12-T*1.3):"
     "b=85+30*sin((X-Y)/20+T)"),
)


def terminal_size():
    try:
        return os.get_terminal_size(1)
    except OSError:
        return os.terminal_size((80, 24))


def make_video(path, filter_graph, width, height):
    """Codifica un clip MP4 real con ffmpeg; no es una secuencia de imágenes."""
    cmd = [
        "ffmpeg", "-y", "-loglevel", "error",
        "-f", "lavfi", "-i", filter_graph.format(w=width, h=height, fps=FPS),
        "-t", str(SECONDS), "-r", str(FPS), "-an",
        "-c:v", "mpeg4", "-q:v", "4", "-pix_fmt", "yuv420p",
        str(path),
    ]
    result = subprocess.run(cmd, stdout=subprocess.DEVNULL,
                            stderr=subprocess.PIPE)
    if result.returncode != 0 or not path.is_file():
        raise SystemExit("no se pudo generar %s con ffmpeg:\n%s" %
                         (path, result.stderr.decode("utf-8", "replace")))


def close_previous():
    """Retira los elementos del demo anterior para poder relanzarlo limpio.

    Los ids son fijos: sin cerrarlos, un segundo lanzamiento actualizaría las
    etiquetas en sus filas antiguas y el vídeo quedaría anclado arriba.
    """
    for element_id in (STAGE_ID, STATUS_ID, BAR_ID, HEADER_ID, HINT_ID, SEP_ID):
        emit("9929;close|%d" % element_id)
    for element_id in list(range(80, 86)) + list(range(101, 104)):
        emit("9929;close|%d" % element_id)


def prepare_clips(width, height, provided):
    """Devuelve [(archivo, título), ...] listos para reproducir."""
    if provided:
        clips = []
        for path in provided:
            source = pathlib.Path(path).expanduser()
            if not source.is_file():
                raise SystemExit("no existe el clip %s" % source)
            clips.append((source, source.stem.upper()))
        return clips

    cache = pathlib.Path(tempfile.gettempdir()) / "markterm-videos"
    cache.mkdir(mode=0o700, parents=True, exist_ok=True)
    clips = []
    for name, title, graph in CLIPS:
        path = cache / ("%s-v%d-%dx%d-%dfps.mp4"
                        % (name, CACHE_VERSION, width, height, FPS))
        if not path.is_file():
            make_video(path, graph, width, height)
        clips.append((path, title))
    return clips


def main():
    require_markterm()
    for tool in ("ffmpeg", "ffprobe"):
        if shutil.which(tool) is None:
            raise SystemExit("VideoView necesita %s en el PATH" % tool)

    cols, rows = terminal_size()
    if cols < 60 or rows < 18:
        raise SystemExit("el demo necesita al menos 60x18; usa una ventana mayor")

    close_previous()

    pixel_rows = min(max(16, (rows - 8) * 2), 56)
    width = min(cols - 4, pixel_rows * 16 // 9)
    width = max(24, width)
    width -= width % 2
    height = width * 9 // 16
    height += height % 2

    # El motor decodifica el stage al doble de resolución por eje: genera los
    # MP4 a ese tamaño para que kitty gane detalle de verdad (sin reescalar).
    clips = prepare_clips(width * 2, height * 2, sys.argv[1:])
    if not clips:
        raise SystemExit("no hay clips que reproducir")
    if len(clips) > 4:
        raise SystemExit("VideoView admite como máximo 4 clips")

    P = THEMES["aurora"]
    left = max(1, (cols - max(width, 58)) // 2)
    offset(left)
    style(P["accent"], None, "bold")
    emit("9934;%d;markterm.tv  ·  VIDEOVIEW  ·  %d CLIPS  ·  %d FPS"
         % (HEADER_ID, len(clips), FPS))
    os.write(1, b"\n")
    style(P["accent_dim"], None, "bold")
    emit("9903;%d" % SEP_ID)
    os.write(1, b"\n")
    style(P["text"], None, "bold")
    emit("9934;%d;%s" % (STATUS_ID, clips[0][1]))
    os.write(1, b"\n")
    offset(left)
    style(P["accent"], None, "bold")
    emit("9934;%d;" % BAR_ID)
    os.write(1, b"\n")
    reset_style()

    # Cada clip es un archivo MP4; el motor se encarga de decodificarlo.
    for index, (path, title) in enumerate(clips):
        emit("9929;videoset|%d|%s|%d|%d|%d|%s"
             % (index, path, FPS, width, height // 2, title))
    emit("9929;videostage|%d|%d|%d" % (STAGE_ID, BAR_ID, STATUS_ID))
    os.write(1, b"\n" * (height // 2))

    style(P["accent"], P["surface"], "bold")
    transport = (
        ("<<", "videoprev"),
        ("-5s", "videoseek|-60"),
        ("Pausa", "videopause"),
        ("+5s", "videoseek|60"),
        (">>", "videonext"),
        ("Modo", "graphtoggle"),
    )
    # Espaciado adaptativo: en 60 columnas los botones deben seguir entrando.
    spacing = 3
    width_used = sum(len(label) + 4 for label, _ in transport)
    if left + width_used + spacing * (len(transport) - 1) > cols:
        spacing = 1
    x = left
    for index, (label, body) in enumerate(transport):
        offset(x)
        emit("9908;%d;%s;%s" % (80 + index, label, body))
        x += len(label) + 4 + spacing
    reset_offset()
    os.write(1, b"\n")

    x = left
    for index, (_, title) in enumerate(clips):
        style(P["accent_dim"], None, "bold")
        offset(x)
        emit("9908;%d;%d %s;video|%d" % (101 + index, index + 1, title, index))
        x += len(title) + 8
    reset_offset()
    os.write(1, b"\n")

    style(P["muted"], None, "dim")
    offset(left)
    # Sin ';': es el separador de campos del OSC 9934 y cortaría la etiqueta.
    hint = "clic en un botón · las flechas y Enter también funcionan con F6"
    if left + len(hint) > cols:
        hint = "clic o F6 + flechas/Enter"
    emit("9934;%d;%s" % (HINT_ID, hint))
    reset_style()
    reset_offset()

    emit("9929;video|0")
    os.write(1, b"\n")


if __name__ == "__main__":
    main()
