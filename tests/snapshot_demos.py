#!/usr/bin/env python3
"""Snapshot de demos para inspección manual/CI."""
import json
import os
import pathlib
import pty
import select
import subprocess
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
BIN = ROOT / "markterm"


def dump_for(script, sleep=2.5):
    fd, state_path = tempfile.mkstemp(prefix="markterm-golden-", suffix=".json")
    os.close(fd)
    master, slave = pty.openpty()
    proc = subprocess.Popen(
        [str(BIN), "--dump-state", state_path, "python3", f"scripts/{script}"],
        stdin=slave, stdout=slave, stderr=slave, start_new_session=True,
    )
    os.close(slave)
    end = time.time() + sleep
    while time.time() < end:
        r, _, _ = select.select([master], [], [], 0.05)
        if r:
            try: os.read(master, 65536)
            except OSError: break
    try: os.write(master, b"\x1b[21~")  # F10: salida limpia de markterm
    except OSError: pass
    try: proc.wait(timeout=2)
    except subprocess.TimeoutExpired:
        proc.kill(); proc.wait()
    try: os.close(master)
    except OSError: pass
    if not os.path.exists(state_path) or os.path.getsize(state_path) == 0:
        try: os.unlink(state_path)
        except OSError: pass
        return None
    data = open(state_path, encoding="utf-8").read()
    os.unlink(state_path)
    return data


def main():
    demos = [
        "markterm-demo-dashboard.py",
        "markterm-demo-form.py",
        "markterm-demo-settings.py",
        "markterm-gallery.py",
        "markterm-demo-style.py",
        "markterm-demo-image.py",
        "markterm-demo-app.py",
    ]
    outdir = ROOT / "tests" / "golden"
    outdir.mkdir(parents=True, exist_ok=True)
    for demo in demos:
        data = dump_for(demo, sleep=2.5)
        if data is None:
            print(f"SKIP {demo}")
            continue
        (outdir / (demo + ".json")).write_text(data, encoding="utf-8")
        state = json.loads(data)
        lines = [r.get("text", "") for r in state.get("rows_data", [])]
        while lines and lines[-1] == "": lines.pop()
        (outdir / (demo + ".txt")).write_text("\n".join(lines) + "\n", encoding="utf-8")
        print(f"OK {demo}")

if __name__ == "__main__":
    raise SystemExit(main())
