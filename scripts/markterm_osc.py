"""Ayuda compartida para los scripts de elementos de markterm.

Solo funcionan cuando el proceso es hijo de markterm, porque los escape codes
que emiten son privados de ese puente PTY.
"""

import os
import select
import sys
import time
import tty


def require_markterm():
    if os.environ.get("MARKTERM") == "1":
        return
    sys.stderr.write(
        "Este script usa escape codes privados de markterm.\n"
        "Ejecútalo dentro del puente:\n"
        "  ./markterm python3 scripts/<este_script>.py [args]\n"
        "  o abre markterm y ejecútalo desde su shell.\n"
    )
    raise SystemExit(2)


def daemonize():
    """El padre termina y el hijo sigue escuchando eventos en segundo plano.

    Solo tiene sentido ejecutar el script desde la shell de markterm: si el
    script es el comando envuelto, markterm termina cuando termina el hijo
    directo.
    """
    if os.fork() > 0:
        os._exit(0)


def emit(payload):
    os.write(1, b"\x1b]" + payload.encode("utf-8") + b"\x07")


def read_reply(timeout=30):
    """Lee una respuesta OSC del hijo (terminada en BEL) desde el PTY."""
    try:
        tty.setraw(0)
    except Exception:
        pass
    data = bytearray()
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        ready, _, _ = select.select([0], [], [], 0.1)
        if not ready:
            continue
        try:
            chunk = os.read(0, 1)
        except OSError:
            break
        if not chunk:
            break
        data.extend(chunk)
        if chunk == b"\x07":
            break
    return data.decode("utf-8", errors="replace").lstrip("\x1b]")


def listen(label, match):
    """Imprime cada evento que coincide hasta Ctrl-C o timeout."""
    print("Esperando eventos (%s). Ctrl-C para salir." % label, flush=True)
    try:
        while True:
            reply = read_reply(60)
            if not reply:
                break
            if reply.startswith(match):
                print("EVENTO: %s" % reply, flush=True)
    except KeyboardInterrupt:
        pass
