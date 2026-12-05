#!/usr/bin/env python3
"""VideoView sobre <image>: actualiza el mismo id con cada frame.

Modo archivo (requiere ffmpeg):
  python3 scripts/markterm-video.py 99 video.mp4 --cols 48 --rows 9 --fps 10

Modo demo, sin dependencias:
  python3 scripts/markterm-video.py --demo 99 --cols 48 --rows 9 --frames 60

El script permanece en primer plano. Ctrl-C lo detiene y deja el último frame.
"""
import argparse
import math
import os
import pathlib
import shutil
import subprocess
import tempfile
import time

from markterm_osc import emit, require_markterm


def write_ppm(path, width, height, pixels):
    tmp = path.with_suffix(".tmp")
    tmp.write_bytes(b"P6\n%d %d\n255\n" % (width, height) + pixels)
    os.replace(tmp, path)


def demo_frame(width, height, frame):
    pixels = bytearray(width * height * 3)
    for y in range(height):
        for x in range(width):
            wave = math.sin((x + frame * 2) * 0.18) + math.cos((y - frame) * 0.30)
            r = int(25 + 60 * (wave + 2) / 4)
            g = int(80 + 120 * (x / max(1, width - 1)))
            b = int(120 + 100 * (1 - y / max(1, height - 1)))
            i = (y * width + x) * 3
            pixels[i:i + 3] = bytes((r, g, b))
    return bytes(pixels)


def read_exact(stream, size):
    buf = bytearray()
    while len(buf) < size:
        chunk = stream.read(size - len(buf))
        if not chunk:
            return None
        buf.extend(chunk)
    return bytes(buf)


def ffmpeg_command(path, width, height, fps):
    vf = ("scale=%d:%d:force_original_aspect_ratio=decrease,"
          "pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=black" %
          (width, height, width, height))
    return ["ffmpeg", "-loglevel", "error", "-i", path,
            "-vf", vf, "-r", str(fps), "-f", "rawvideo",
            "-pix_fmt", "rgb24", "pipe:1"]


def main():
    parser = argparse.ArgumentParser(description="VideoView para markterm")
    parser.add_argument("id", nargs="?", type=int, default=99)
    parser.add_argument("path", nargs="?", help="archivo de vídeo (ffmpeg)")
    parser.add_argument("--demo", action="store_true",
                        help="animación sintética, sin ffmpeg")
    parser.add_argument("--cols", type=int, default=48)
    parser.add_argument("--rows", type=int, default=9)
    parser.add_argument("--fps", type=float, default=10.0)
    parser.add_argument("--frames", type=int, default=0,
                        help="límite de frames; 0 = hasta el final o Ctrl-C")
    parser.add_argument("--loop", action="store_true",
                        help="repetir el vídeo al terminar")
    args = parser.parse_args()

    require_markterm()
    try:
        term_cols, term_rows = os.get_terminal_size(1)
    except OSError:
        term_cols, term_rows = 80, 24
    cols = min(max(4, args.cols), max(4, term_cols))
    rows = min(max(2, args.rows), max(2, term_rows - 3))
    if not args.demo and (args.path is None or shutil.which("ffmpeg") is None):
        raise SystemExit("VideoView requiere un archivo y ffmpeg, o usa --demo")

    width, height = cols, rows * 2
    frame_size = width * height * 3
    cache = pathlib.Path(tempfile.gettempdir()) / "markterm-images"
    cache.mkdir(mode=0o700, parents=True, exist_ok=True)
    ppm = cache / ("video-%d-%d.ppm" % (os.getpid(), args.id))

    first = demo_frame(width, height, 0) if args.demo else None
    if first is not None:
        write_ppm(ppm, width, height, first)
        os.write(1, b"\n")
        emit("9937;%d;VideoView;%s" % (args.id, ppm))
        os.write(1, b"\n" * (rows + 1))
        print("VideoView: %dx%d, %.0f fps. Ctrl-C para detener." %
              (width, height, args.fps), flush=True)
        first = None

    delay = 1.0 / max(0.1, args.fps)
    count = 0
    ffmpeg = None
    try:
        while args.frames <= 0 or count < args.frames:
            started = time.monotonic()
            if args.demo:
                frame = demo_frame(width, height, count)
            else:
                if ffmpeg is None:
                    ffmpeg = subprocess.Popen(
                        ffmpeg_command(args.path, width, height, args.fps),
                        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
                frame = read_exact(ffmpeg.stdout, frame_size)
                if frame is None:
                    ffmpeg.wait()
                    ffmpeg = None
                    if args.loop:
                        continue
                    break
            if count == 0 and not args.demo:
                # El primer frame también reserva las filas del overlay.
                write_ppm(ppm, width, height, frame)
                os.write(1, b"\n")
                emit("9937;%d;VideoView;%s" % (args.id, ppm))
                os.write(1, b"\n" * (rows + 1))
                print("VideoView: %dx%d, %.0f fps. Ctrl-C para detener." %
                      (width, height, args.fps), flush=True)
            elif count > 0 or not args.demo:
                write_ppm(ppm, width, height, frame)
                emit("9937;%d;VideoView;%s" % (args.id, ppm))
            count += 1
            elapsed = time.monotonic() - started
            if delay > elapsed:
                time.sleep(delay - elapsed)
    except KeyboardInterrupt:
        pass
    finally:
        if ffmpeg is not None:
            ffmpeg.terminate()
            try:
                ffmpeg.wait(timeout=1)
            except subprocess.TimeoutExpired:
                ffmpeg.kill()


if __name__ == "__main__":
    main()
