#!/usr/bin/env python3
"""Helper para markterm-demo-http: ejecuta curl y actualiza el historial via OSC."""
import os
import subprocess
import sys
import time
from urllib.parse import urlparse


def emit(payload):
    os.write(1, f"\x1b]{payload}\x07".encode())


def short_url(url):
    try:
        p = urlparse(url)
        s = (p.netloc + p.path) or url
    except Exception:
        s = url
    return s[:40]


def main():
    if len(sys.argv) < 6:
        return 2
    url, status_id, hist_id, lat_id, log_path = (
        sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5]
    )
    url = (url or "").strip() or "https://httpbin.org/get"
    emit(f"9925;{status_id};...;busy")
    t0 = time.time()
    ms = 0
    code = "ERR"
    try:
        cp = subprocess.run(
            ["curl", "-sS", "-m", "8", "-w", "\n__CODE__:%{http_code}", url],
            capture_output=True, text=True, timeout=12,
        )
        out = cp.stdout
        if "__CODE__:" in out:
            out, code = out.rsplit("__CODE__:", 1)
            code = code.strip() or "?"
        body = out.strip().replace("\n", " ")[:48]
        ms = int((time.time() - t0) * 1000)
        stamp = time.strftime("%H:%M:%S")
        msg = f"{stamp}  {code:>3}  {ms:>4}ms  {short_url(url)}  {body}".rstrip()
    except Exception as e:
        ms = int((time.time() - t0) * 1000)
        stamp = time.strftime("%H:%M:%S")
        msg = f"{stamp}  ERR        {short_url(url)}  {e}"
    msg = msg.replace(";", ",").replace("|", "/").replace("\x1b", "").replace("\x07", "")
    try:
        with open(log_path, "a", encoding="utf-8") as f:
            f.write(msg + "\n")
        with open(log_path, "r", encoding="utf-8") as f:
            lines = [ln.rstrip("\n") for ln in f.readlines()[-8:]]
    except Exception:
        lines = [msg]
    hist = "~".join(lines).replace(";", ",").replace("|", "/") or "(sin peticiones)"
    emit(f"9929;body|{hist_id}|{hist}")
    emit(f"9929;sparkpush|{lat_id}|{ms}")
    emit(f"9925;{status_id};{code};done")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
