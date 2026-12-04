#!/usr/bin/env python3
"""Métricas reales del sistema para markterm Studio.

La acción `spawn` de un botón ejecuta este script; su salida son OSC que el
puente interpreta, así que las barras se actualizan sin que el demo escuche
eventos. Solo tiene sentido dentro de markterm.
"""
import math
import os
import sys
import time


if os.environ.get("MARKTERM") != "1":
    sys.exit(0)


def emit(payload):
    os.write(1, b"\x1b]" + payload.encode("utf-8") + b"\x07")


def cpu_percent():
    try:
        load = os.getloadavg()[0]
        cpus = os.cpu_count() or 1
        return max(1, min(100, round(load * 100.0 / cpus)))
    except (OSError, AttributeError):
        return 25


def memory_percent():
    values = {}
    try:
        with open("/proc/meminfo", "r", encoding="ascii") as meminfo:
            for line in meminfo:
                key, _, rest = line.partition(":")
                values[key] = int(rest.split()[0])
    except (OSError, ValueError, IndexError):
        return 45
    total = values.get("MemTotal", 0)
    available = values.get("MemAvailable", values.get("MemFree", 0))
    if total <= 0:
        return 45
    return max(1, min(100, round(100.0 * (total - available) / total)))


def network_bytes():
    total = 0
    try:
        with open("/proc/net/dev", "r", encoding="ascii") as dev:
            for line in dev.readlines()[2:]:
                fields = line.split(":", 1)[1].split()
                total += int(fields[0]) + int(fields[8])
    except (OSError, ValueError, IndexError):
        return None
    return total


def network_percent():
    first = network_bytes()
    if first is None:
        return 12
    time.sleep(0.2)  # pequeña muestra para calcular el caudal actual
    second = network_bytes()
    if second is None or second < first:
        return 0
    kbps = (second - first) / 0.2 / 1024.0
    # 0..10 MB/s en escala logarítmica, como porcentaje de la barra.
    return max(0, min(100, round(100.0 * min(1.0, math.sqrt(max(0.0, kbps)) / 100.0))))


cpu = cpu_percent()
mem = memory_percent()
net = network_percent()
# CPU se dibuja como sparkline: cada refresco añade una muestra.
emit("9929;sparkpush|51|%d" % cpu)
emit("9928;42;MEM;%d;100" % mem)
emit("9928;43;RED;%d;100" % net)
emit("9925;44;ACTUALIZADO;toast|CPU %d%% - RAM %d%% - RED %d%%|50" % (cpu, mem, net))
# La barra de estado global del pie también refleja la última lectura.
emit("9933;70;ink;green;bold")
emit("9925;70;ACTUALIZADO")
