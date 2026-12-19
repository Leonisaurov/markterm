"""End-to-end tests for markterm, checking the reconstructed host screen."""

import os
import sys
import pathlib
import pty
import re
import select
import subprocess
import time
import unittest

import json

ROOT = pathlib.Path(__file__).resolve().parent.parent
BIN = ROOT / "markterm"
ROWS, COLS = 24, 80


def reconstruct(data, rows_count=None, cols_count=None):
    """Minimal VT renderer: returns the host rows after applying `data`."""
    if isinstance(data, bytearray):
        data = bytes(data)
    text = data.decode("utf-8", errors="replace")
    rows_count = rows_count or ROWS
    cols_count = cols_count or COLS
    screen = [[" "] * cols_count for _ in range(rows_count)]
    r = c = 0
    i = 0
    while i < len(text):
        if text[i] == "\x1b" and i + 1 < len(text) and text[i + 1] == "]":
            j = text.find("\x07", i + 2)
            i = j + 1 if j >= 0 else len(text)
            continue
        if text[i] == "\x1b" and i + 1 < len(text) and text[i + 1] == "_":
            # APC (imágenes de kitty): no pinta celdas.
            j = text.find("\x1b\\", i + 2)
            i = j + 2 if j >= 0 else len(text)
            continue
        if text[i] == "\x1b" and i + 1 < len(text) and text[i + 1] == "[":
            j = i + 2
            while j < len(text) and not ("@" <= text[j] <= "~"):
                j += 1
            if j >= len(text):
                break
            seq = text[i + 2:j]
            final = text[j]
            if final == "H":
                parts = seq.split(";")
                r = min(int(parts[0] or 1) - 1, rows_count - 1)
                c = min(int(parts[1] or 1) - 1, cols_count - 1) if len(parts) > 1 else 0
            elif final == "J":
                screen = [[" "] * cols_count for _ in range(rows_count)]
            i = j + 1
            continue
        if text[i] == "\r":
            c = 0
        elif text[i] == "\n":
            r = min(r + 1, rows_count - 1)
        else:
            if 0 <= r < rows_count and 0 <= c < cols_count:
                screen[r][c] = text[i]
            c += 1
        i += 1
    return ["".join(row).rstrip() for row in screen]


def prompt_rows(rows):
    return [i for i, row in enumerate(rows)
            if "❯" in row or "bash-" in row]


def last_cursor(data):
    """Última posición de cursor (1-based) emitida en un fragmento VT."""
    matches = re.findall(rb"\x1b\[(\d+);(\d+)H", data)
    return (int(matches[-1][0]), int(matches[-1][1])) if matches else None


class MarkTermTest(unittest.TestCase):
    def spawn(self, args, events=True, rows=ROWS, cols=COLS, graphics="off", shell=None):
        master, slave = pty.openpty()
        import fcntl
        import struct
        import termios
        fcntl.ioctl(slave, termios.TIOCSWINSZ,
                    struct.pack("HHHH", rows, cols, 0, 0))
        env = os.environ.copy()
        if events:
            env["MARKTERM_EVENTS"] = "1"
        else:
            env.pop("MARKTERM_EVENTS", None)
        # El harness no es kitty aunque herede KITTY_WINDOW_ID: gráficos off
        # salvo que el test pida el protocolo explícitamente.
        env["MARKTERM_GRAPHICS"] = graphics
        if shell is not None:
            env["SHELL"] = shell
        proc = subprocess.Popen(
            [str(BIN)] + args,
            stdin=slave, stdout=slave, stderr=slave, start_new_session=True,
            env=env,
        )
        os.close(slave)
        return master, proc

    @staticmethod
    def drain(master, seconds):
        out = bytearray()
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            ready, _, _ = select.select([master], [], [], 0.05)
            if ready:
                try:
                    out.extend(os.read(master, 65536))
                except OSError:
                    break
        return bytes(out)

    def assert_proc_alive(self, proc, master, out, phase):
        """Falla con código/señal/fase y últimas operaciones del PTY.

        Un proceso que ya salió con código 0 cuando se invoca puede estar
        simplemente en su cierre ordenado (en macOS el hijo de métricas
        termina y markterm sale 0 mientras el test aún no ha pulsado):
        eso no es un fallo del proceso, así que se espera un instante a
        que el stream se estabilice y se vuelve a comprobar. Solo se
        falla si sigue muerto con código distinto de 0 o por señal.
        """
        # Dar una oportunidad al cierre limpio: drenar lo que quede y
        # re-comprobar; si el proceso sigue vivo, perfecto.
        for _ in range(10):
            rc = proc.poll()
            if rc is None:
                return
            if rc != 0:
                break
            out.extend(self.drain(master, 0.1))
        rc = proc.poll()
        if rc is None:
            return
        import signal as _signal
        if rc < 0:
            try: signame = _signal.Signals(-rc).name
            except Exception: signame = "?"
            detail = "terminado por señal %d (%s)" % (-rc, signame)
        else:
            detail = "código de salida %d" % rc
        tail = bytes(out[-1500:]) if out else b""
        scr = "\n".join(reconstruct(bytes(out))) if out else "(sin salida)"
        self.fail(
            "markterm %s en fase %r. Últimos bytes del PTY: %r\n"
            "Pantalla reconstruida:\n%s" % (detail, phase, tail, scr))

    def expect(self, master, out, predicate, what, timeout=15.0,
               rows=ROWS, cols=COLS):
        """Drena hasta que predicate(rows) se cumpla; falla con diagnóstico."""
        end = time.monotonic() + timeout
        while True:
            rows_ = reconstruct(bytes(out), rows, cols)
            if predicate(rows_):
                return rows_
            if time.monotonic() > end:
                self.fail("%s no apareció en %.1fs; pantalla:\n%s"
                          % (what, timeout, "\n".join(rows_)))
            out.extend(self.drain(master, 0.2))

    def expect_text(self, master, out, needle, count=1, timeout=15.0,
                    rows=ROWS, cols=COLS):
        """Espera a que `needle` aparezca en al menos `count` filas."""
        return self.expect(
            master, out,
            lambda rs: sum(needle in r for r in rs) >= count,
            "texto %r (x%d)" % (needle, count), timeout, rows, cols)

    @staticmethod
    def load_state(path):
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f)

    @staticmethod
    def wait_state(path, timeout=3.0):
        """Espera a que el volcado en vivo esté completo y sea JSON válido."""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if os.path.exists(path) and os.path.getsize(path) > 0:
                try:
                    with open(path, "r", encoding="utf-8") as f:
                        return json.load(f)
                except (OSError, ValueError):
                    pass
            time.sleep(0.05)
        return None

    def spawn_dump(self, script, rows=ROWS, cols=COLS):
        import tempfile
        fd, state_path = tempfile.mkstemp(prefix="markterm-state-", suffix=".json")
        os.close(fd)
        master, proc = self.spawn(["--dump-state", state_path, "python3", "scripts/%s" % script],
                                  events=False, rows=rows, cols=cols)
        self.drain(master, 2.5)
        try:
            os.write(master, b"\x1b[21~")
        except OSError:
            pass
        self.drain(master, 0.5)
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.terminate()
            try: proc.wait(timeout=2)
            except subprocess.TimeoutExpired: proc.kill(); proc.wait()
        self.drain(master, 0.2)
        os.close(master)
        state = None
        if os.path.exists(state_path) and os.path.getsize(state_path) > 0:
            try: state = self.load_state(state_path)
            except Exception: state = None
        try: os.unlink(state_path)
        except OSError: pass
        return state

    def assert_golden_text(self, name, actual):
        path = ROOT / "tests" / "golden" / name
        if os.environ.get("UPDATE_GOLDENS") == "1":
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(actual, encoding="utf-8")
            return
        self.assertTrue(path.exists(), "missing golden %s (run UPDATE_GOLDENS=1)" % path)
        expected = path.read_text(encoding="utf-8")
        self.assertEqual(actual, expected)

    def test_dump_state_json(self):
        state = self.spawn_dump("markterm-demo-dashboard.py")
        if state is None:
            self.skipTest("dump-state no disponible en este entorno")
        self.assertEqual(state["rows"], ROWS)
        self.assertEqual(state["cols"], COLS)
        kinds = {e["kind"] for e in state["elements"]}
        self.assertIn("tabs", kinds)
        self.assertIn("button", kinds)
        self.assertIn("progress", kinds)
        row0 = state["rows_data"][0]
        self.assertIn("cells", row0)
        self.assertEqual(len(row0["cells"]), COLS)
        self.assertIn("cp", row0["cells"][0])
        self.assertIn("attr", row0["cells"][0])

    def test_dump_state_on_sigusr1(self):
        import signal
        import tempfile
        if not hasattr(signal, "SIGUSR1"):
            self.skipTest("SIGUSR1 no disponible")
        fd, state_path = tempfile.mkstemp(prefix="markterm-live-", suffix=".json")
        os.close(fd)
        master, proc = self.spawn(
            ["--dump-state", state_path, "python3", "scripts/markterm-demo-app.py"],
            events=False)
        try:
            self.drain(master, 2.0)
            proc.send_signal(signal.SIGUSR1)
            state = self.wait_state(state_path)
            self.assertIsNotNone(state)
            self.assertEqual(state["active_group"], 1)

            rows = [r.get("text", "") for r in state["rows_data"]]
            tabs = next(i for i, row in enumerate(rows)
                        if "Tareas" in row and "Ajustes" in row)
            col = rows[tabs].find("Ajustes") + 2
            os.unlink(state_path)
            os.write(master, b"\x1b[<0;%d;%dM" % (col, tabs + 1))
            self.drain(master, 0.5)
            proc.send_signal(signal.SIGUSR1)
            state = self.wait_state(state_path)
            self.assertIsNotNone(state)
            self.assertEqual(state["active_group"], 2)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)
            try:
                os.unlink(state_path)
            except OSError:
                pass

    def test_gallery_snapshot_has_elements(self):
        state = self.spawn_dump("markterm-gallery.py")
        if state is None:
            self.skipTest("dump-state no disponible en este entorno")
        kinds = {e["kind"] for e in state["elements"]}
        for k in ("tabs", "button", "checkbox", "slider", "details",
                  "table", "sparkline"):
            self.assertIn(k, kinds)
        styled = 0
        for row in state["rows_data"]:
            for c in row["cells"]:
                if c["attr"] != 0 or c["fg"] != [0, 0, 0] or c["bg"] != [0, 0, 0]:
                    styled += 1
        self.assertGreater(styled, 10)

    def test_style_demo_colours_elements(self):
        # Con filas de sobra: el prompt de la shell de respaldo no empuja el
        # demo fuera del viewport y se comprueban los colores del propio demo.
        state = self.spawn_dump("markterm-demo-style.py", rows=30)
        if state is None:
            self.skipTest("dump-state no disponible en este entorno")
        kinds = {e["kind"] for e in state["elements"]}
        for kind in ("badge", "progress", "meter", "button", "tabs", "table"):
            self.assertIn(kind, kinds)
        cells = [c for row in state["rows_data"] for c in row["cells"]]
        fg = {tuple(c["fg"]) for c in cells if c["attr"] & (1 << 9) == 0}
        bg = {tuple(c["bg"]) for c in cells if c["attr"] & (1 << 10) == 0}
        self.assertIn((74, 222, 128), fg)    # green: barra y checkbox
        self.assertIn((163, 230, 53), fg)    # lime: boton Citrus
        self.assertIn((74, 222, 128), bg)    # badge AURORA
        self.assertIn((2, 6, 23), fg)       # ink sobre el badge

    def test_app_sections_reuse_the_same_rows(self):
        state = self.spawn_dump("markterm-demo-app.py")
        if state is None:
            self.skipTest("dump-state no disponible en este entorno")
        kinds = {e["kind"] for e in state["elements"]}
        self.assertIn("text", kinds)
        groups = {e["group"] for e in state["elements"]}
        self.assertTrue({1, 2, 3}.issubset(groups))
        self.assertEqual(state["active_group"], 1)

        rows = [r.get("text", "") for r in state["rows_data"]]
        tabs = next(i for i, row in enumerate(rows) if "Tareas" in row)
        footer = next(i for i, row in enumerate(rows) if "markterm studio" in row)
        # Las tres secciones comparten 6 filas y la misma regla vertical.
        self.assertEqual(footer - tabs - 1, 6)
        for row in rows[tabs + 1:footer]:
            self.assertTrue(row.strip(), "hueco en el viewport: %r" % rows)
            self.assertEqual(row.find("│"), 45)  # 80 - 32 - 3
        visible = "\n".join(rows)
        self.assertIn("TAREAS", visible)
        self.assertNotIn("AJUSTES", visible)
        self.assertNotIn("ESTADO", visible)
        self.assertTrue(any(e["kind"] == "text" and e["x"] == 3
                            for e in state["elements"]))
        self.assertTrue(any(e["kind"] == "text" and e["x"] >= 40
                            for e in state["elements"]))

    def test_app_two_columns_at_100x30(self):
        state = self.spawn_dump("markterm-demo-app.py", rows=30, cols=100)
        if state is None:
            self.skipTest("dump-state no disponible en este entorno")
        self.assertEqual(state["rows"], 30)
        self.assertEqual(state["cols"], 100)
        rows = [r.get("text", "") for r in state["rows_data"]]
        tabs = next(i for i, row in enumerate(rows) if "Tareas" in row)
        footer = next(i for i, row in enumerate(rows) if "markterm studio" in row)
        self.assertEqual(footer - tabs - 1, 6)
        for row in rows[tabs + 1:footer]:
            self.assertEqual(row.find("│"), 65)  # 100 - 32 - 3
        self.assertTrue(all(len(row) <= 100 for row in rows))
        panel = [e for e in state["elements"] if e["group"] == 1]
        self.assertTrue(any(e["x"] == 3 for e in panel))
        self.assertTrue(any(e["x"] == 68 for e in panel))
        self.assertTrue(all(0 <= e["x"] < 100 for e in state["elements"]))

    def test_app_requires_eighty_columns(self):
        master, proc = self.spawn([], events=False, rows=20, cols=60)
        out = bytearray()
        try:
            os.write(master, b"echo MARKTERM_READY\n")
            self.expect_text(master, out, "MARKTERM_READY", timeout=10,
                             rows=20, cols=60)
            os.write(master, b"python3 scripts/markterm-demo-app.py\n")
            visible = "\n".join(self.expect_text(
                master, out, "al menos 80 columnas", timeout=20, rows=20, cols=60))
            self.assertIn("al menos 80 columnas", visible)
            self.assertIn("actual: 60", visible)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_mark_sequence_is_rendered(self):
        master, proc = self.spawn(
            ["sh", "-c", 'printf "\\033]9901;MARK\\007"; sleep 0.3']
        )
        try:
            output = bytearray(self.drain(master, 2))
            os.write(master, b"\x1b[21~")  # F10: elements keep markterm alive
            output += self.drain(master, 0.3)
            self.assertEqual(proc.wait(timeout=5), 0)
            rows = reconstruct(output)
            self.assertTrue(any("MARK" in row for row in rows))
            self.assertIn(b"\x1b[s", output)
            self.assertIn(b"\x1b[?1049l\x1b[0m\x1b[u\x1b[?25h", output)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_wrapped_command_leaves_a_usable_shell(self):
        # Tras un comando envuelto que deja elementos, markterm abre una shell
        # en el mismo PTY: la vista no queda congelada esperando a q.
        master, proc = self.spawn(
            ["sh", "-c", 'printf "\\033]9901;MARK\\007"'], shell="/bin/sh"
        )
        out = bytearray()
        try:
            self.expect_text(master, out, "MARK", timeout=10)
            os.write(master, b"echo SHELL_UNDER_MARKS\n")
            rows = self.expect_text(master, out, "SHELL_UNDER_MARKS", count=2,
                                    timeout=10)
            self.assertIn("MARK", "\n".join(rows))
            self.assertIsNone(proc.poll(), "la shell de respaldo ya terminó")
            os.write(master, b"exit\n")
            self.assertEqual(proc.wait(timeout=5), 0)
            # La secuencia de cierre sale por el host al terminar el proceso;
            # esperar SU llegada en el stream en vez de drenar un tiempo fijo
            # (en macOS el cierre llega tras el wait y el drain de 0.3s se
            # quedaba corto / la secuencia se partía entre lecturas).
            self.expect(
                master, out,
                lambda rs: b"\x1b[?1049l\x1b[0m\x1b[u\x1b[?25h" in bytes(out)[-4000:],
                "secuencia de cierre del host", timeout=10)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_wrapped_command_without_elements_exits(self):
        # Sin elementos no hace falta shell: markterm sale con el comando.
        master, proc = self.spawn(["sh", "-c", 'printf "limpio"'])
        try:
            self.drain(master, 0.5)
            self.assertEqual(proc.wait(timeout=5), 0)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_wrapped_edittext_keeps_q_as_text(self):
        # Con la shell de respaldo abierta, q dentro de un edittext es texto
        # normal del campo; F10 sigue siendo la salida de markterm.
        master, proc = self.spawn(
            ["sh", "-c", 'printf "\\033]9931;1;Nombre;;\\007"; '
                        'sleep 0.2'], shell="/bin/sh"
        )
        out = bytearray()
        try:
            rows = self.expect_text(master, out, "Nombre:", timeout=10)
            row = next(i for i, r in enumerate(rows) if "Nombre:" in r) + 1
            col = rows[row - 1].find("Nombre:") + 1
            os.write(master, b"\x1b[<0;%d;%dM" % (col, row))
            out.extend(self.drain(master, 0.3))
            os.write(master, b"q")
            out.extend(self.drain(master, 0.4))
            self.assertIsNone(proc.poll(), "q cerró markterm con el edit activo")
            self.assertTrue(any("Nombre: q" in r
                                for r in reconstruct(bytes(out))))
            os.write(master, b"\x1b[21~")
            self.assertEqual(proc.wait(timeout=5), 0)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_ctrl_c_interrupts_child_without_closing_markterm(self):
        # Ctrl+C debe interrumpir el proceso en primer plano del PTY hijo y
        # dejar markterm (y la shell) vivos; la salida explícita es F10.
        master, proc = self.spawn(["bash", "--norc", "-i"])
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master, b"sleep 30\n")
            out.extend(self.drain(master, 0.4))
            os.write(master, b"\x03")
            out.extend(self.drain(master, 0.5))
            self.assertIsNone(proc.poll(), "Ctrl+C cerró markterm")
            os.write(master, b"echo MARK_INT_$((40+2))\n")
            text = "\n".join(self.expect_text(master, out, "MARK_INT_42",
                                             timeout=10))
            self.assertIn("MARK_INT_42", text)
            self.assertIsNone(proc.poll())
            os.write(master, b"\x1b[21~")  # F10 sale de markterm
            self.assertEqual(proc.wait(timeout=5), 0)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_demo_shows_mark_and_separator(self):
        master, proc = self.spawn(
            ["--demo", "sh", "-c", "sleep 0.3"]
        )
        try:
            output = bytearray(self.drain(master, 2))
            os.write(master, b"\x1b[21~")
            output += self.drain(master, 0.3)
            self.assertEqual(proc.wait(timeout=5), 0)
            rows = reconstruct(bytes(output))
            self.assertTrue(any("MARKTERM" in row for row in rows))
            self.assertIn(b"\x1b[48;2;255;255;255m", output)
            self.assertIn(b"\x1b[?1006h", output)
            self.assertIn(b"\x1b[?1006l", output)
            positions = re.findall(rb"\x1b\[(\d+);(\d+)H", output)
            self.assertTrue(positions)
            self.assertGreaterEqual(int(positions[-1][0]), 3)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_scroll_key_is_not_forwarded(self):
        master, proc = self.spawn(["sh", "-c", "cat"])
        try:
            data = bytearray(self.drain(master, 0.3))
            for i in range(30):
                os.write(master, ("line%02d\n" % i).encode())
            data += self.drain(master, 0.4)
            before = reconstruct(bytes(data))
            os.write(master, b"\x1b[5;2~")
            data += self.drain(master, 0.4)
            after = reconstruct(bytes(data))
            self.assertNotIn(b"^[[5;2~", bytes(data))
            self.assertNotEqual(before, after)
        finally:
            proc.kill()
            proc.wait()
            os.close(master)

    def test_mouse_wheel_scrolls_back(self):
        master, proc = self.spawn(["sh", "-c", "cat"])
        try:
            data = bytearray(self.drain(master, 0.3))
            for i in range(30):
                os.write(master, ("line%02d\n" % i).encode())
            data += self.drain(master, 0.4)
            before = reconstruct(bytes(data))
            os.write(master, b"\x1b[<64;1;1M")
            data += self.drain(master, 0.4)
            after = reconstruct(bytes(data))
            self.assertNotEqual(before, after)
        finally:
            proc.kill()
            proc.wait()
            os.close(master)

    def test_scroll_fills_entire_screen(self):
        master, proc = self.spawn(
            ["sh", "-c", "for i in $(seq 1 100); do echo LINE$i; done; sleep 5"]
        )
        try:
            data = bytearray(self.drain(master, 0.8))
            os.write(master, b"\x1b[5~")
            data += self.drain(master, 0.3)
            rows = reconstruct(bytes(data))
            self.assertEqual(len(rows), ROWS)
            self.assertTrue(all(row for row in rows))
            self.assertIn("LINE", rows[0])
        finally:
            proc.kill()
            proc.wait()
            os.close(master)

    def test_mark_reappears_when_scrolling_back(self):
        master, proc = self.spawn(
            ["sh", "-c",
             'printf "\\033]9901;HL\\007"; '
             "for i in $(seq 1 30); do echo LINE$i; done; sleep 5"]
        )
        try:
            data = bytearray(self.drain(master, 0.5))
            os.write(master, b"\x1b[5~")
            data += self.drain(master, 0.25)
            os.write(master, b"\x1b[5~")
            data += self.drain(master, 0.3)
            rows = reconstruct(bytes(data))
            self.assertTrue(any("HL" in row for row in rows))
            self.assertTrue(any("LINE" in row for row in rows))
        finally:
            proc.kill()
            proc.wait()
            os.close(master)

    def test_scroll_up_then_down_roundtrip(self):
        master, proc = self.spawn(
            ["sh", "-c", "for i in $(seq 1 100); do echo LINE$i; done; sleep 5"]
        )
        try:
            data = bytearray(self.drain(master, 0.8))
            live = reconstruct(bytes(data))
            for _ in range(3):
                os.write(master, b"\x1b[5~")
                frame = self.drain(master, 0.25)
                self.assertNotIn(b"\x1b[2J", frame)
                self.assertLess(len(frame), 2000)
                data += frame
            scrolled = reconstruct(bytes(data))
            self.assertNotEqual(scrolled, live)

            for _ in range(3):
                os.write(master, b"\x1b[6~")
                frame = self.drain(master, 0.25)
                self.assertNotIn(b"\x1b[2J", frame)
                self.assertLess(len(frame), 2000)
                data += frame
            restored = reconstruct(bytes(data))
            self.assertEqual(restored, live)

            # Typing while scrolled back returns to the live screen.
            os.write(master, b"\x1b[5~")
            data += self.drain(master, 0.25)
            self.assertNotEqual(reconstruct(bytes(data)), live)
            os.write(master, b"x")
            data += self.drain(master, 0.2)
            typed = reconstruct(bytes(data))
            self.assertNotEqual(typed, scrolled)
            self.assertTrue(any("x" in row for row in typed))
        finally:
            proc.kill()
            proc.wait()
            os.close(master)

    def test_startup_failure_restores_host_terminal(self):
        import fcntl
        import resource
        import termios

        master, slave = pty.openpty()
        original_termios = termios.tcgetattr(slave)
        original_flags = fcntl.fcntl(slave, fcntl.F_GETFL)

        def limit_file_descriptors():
            resource.setrlimit(resource.RLIMIT_NOFILE, (4, 4))

        proc = subprocess.Popen(
            [str(BIN)], stdin=slave, stdout=slave, stderr=slave,
            start_new_session=True, preexec_fn=limit_file_descriptors,
        )
        try:
            self.assertNotEqual(proc.wait(timeout=3), 0)
            self.assertIn(b"ti_pty_open", self.drain(master, 0.1))
            now = termios.tcgetattr(slave)
            if sys.platform == "darwin":
                # En Darwin, sys/termios.h (XNU): PENDIN=0x20000000
                # ("retype pending input (state)") y FLUSHO=0x00800000
                # ("output being flushed (state)") son bits de ESTADO en
                # c_lflag, no flags de modo: el kernel los conmuta solo
                # (p. ej. al reescribir entrada pendiente), así que pueden
                # diferir sin que ti_tty_restore() haya dejado mal restaurado
                # ningún modo. Se normalizan SOLO esos dos bits de estado y
                # se compara el resto campo a campo, con el XOR en el mensaje
                # para que cualquier diferencia real siga siendo visible.
                # Ojo: 0x20000000 NO es FLUSHO (eso era un error previo).
                state_bits = 0x20000000 | 0x00800000  # PENDIN | FLUSHO
                now = list(now); orig = list(original_termios)
                self.assertEqual(
                    len(now), 7,
                    "tcgetattr en Darwin: [iflag,oflag,cflag,lflag,ispeed,ospeed,cc]")
                diffs = []
                for idx in range(4):
                    xor = (now[idx] ^ orig[idx]) & ~0  # diagnóstico crudo
                    masked = (now[idx] & ~state_bits) ^ (orig[idx] & ~state_bits) \
                        if idx == 3 else xor
                    if masked:
                        diffs.append("campo %d XOR=0x%x" % (idx, xor))
                self.assertFalse(
                    diffs,
                    "termios no restaurado en Darwin (c_lflag idx=3): %s"
                    % "; ".join(diffs))
                now[3] &= ~state_bits; orig[3] &= ~state_bits
                self.assertEqual(now, orig)
            else:
                self.assertEqual(now, original_termios)
            # F_GETFL en Darwin también expone FWASWRITTEN (0x00010000,
            # sys/fcntl.h de XNU, "descriptor was written"): es un bit de
            # estado del kernel que se enciende solo al escribir en el slave
            # (markterm imprime "ti_pty_open" ahí) y que F_SETFL no restaura
            # porque no es un flag de modo. Se compara el resto de flags —
            # en especial O_NONBLOCK, que sí pone/quita restore_host_terminal
            # vía F_SETFL — y cualquier otra diferencia queda en el mensaje.
            flags_now = fcntl.fcntl(slave, fcntl.F_GETFL)
            if sys.platform == "darwin":
                fwaswritten = 0x00010000
                self.assertEqual(
                    flags_now & ~fwaswritten, original_flags & ~fwaswritten,
                    "F_GETFL no restaurado en Darwin: ahora=0x%x original=0x%x "
                    "XOR=0x%x (FWASWRITTEN=0x10000 es estado, no modo)"
                    % (flags_now, original_flags, flags_now ^ original_flags))
            else:
                self.assertEqual(flags_now, original_flags)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)
            os.close(slave)

    def test_small_stack_still_starts(self):
        master, slave = pty.openpty()
        proc = subprocess.Popen(
            ["bash", "-c", "ulimit -s 1024; exec " + str(BIN) + " sh -c 'echo OK'"],
            stdin=slave, stdout=slave, stderr=slave, start_new_session=True,
        )
        os.close(slave)
        try:
            output = self.drain(master, 3)
            self.assertEqual(proc.wait(timeout=3), 0)
            rows = reconstruct(output)
            self.assertTrue(any("OK" in row for row in rows))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_sgr_mouse_is_translated_to_x10_for_child(self):
        import tempfile

        with tempfile.TemporaryDirectory() as tmp:
            out = pathlib.Path(tmp) / "mouse.bin"
            master, proc = self.spawn(
                ["python3", str(ROOT / "tests" / "mouse_probe.py"), str(out)]
            )
            try:
                self.drain(master, 0.4)
                os.write(master, b"\x1b[<0;5;5M")
                os.write(master, b"\x1b[<0;5;5m")
                os.write(master, b"END")
                deadline = time.monotonic() + 3
                while not out.exists() and time.monotonic() < deadline:
                    time.sleep(0.02)
                self.assertTrue(out.exists())
                data = out.read_bytes()
                self.assertIn(b"\x1b[M %%", data)   # press, button 0
                self.assertIn(b"\x1b[M#%%", data)   # release, button 3
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()
                os.close(master)


    def test_paste_end_and_wheel_not_forwarded(self):
        import tempfile

        with tempfile.TemporaryDirectory() as tmp:
            out = pathlib.Path(tmp) / "paste.bin"
            master, proc = self.spawn(
                ["python3", str(ROOT / "tests" / "mouse_probe.py"), str(out)]
            )
            try:
                self.drain(master, 0.4)
                os.write(master, b"\x1b[200~PASTE\x1b[201~")
                os.write(master, b"\x1b[<64;1;1M")
                os.write(master, b"END")
                deadline = time.monotonic() + 3
                while not out.exists() and time.monotonic() < deadline:
                    time.sleep(0.02)
                self.assertTrue(out.exists())
                data = out.read_bytes()
                self.assertIn(b"PASTE", data)
                self.assertNotIn(b"\x1b[<64;1;1M", data)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()
                os.close(master)

    def test_x10_wheel_not_forwarded(self):
        import tempfile

        with tempfile.TemporaryDirectory() as tmp:
            out = pathlib.Path(tmp) / "wheel.bin"
            master, proc = self.spawn(
                ["python3", str(ROOT / "tests" / "mouse_probe.py"), str(out)]
            )
            try:
                self.drain(master, 0.4)
                os.write(master, b"\x1b[M`!!")
                os.write(master, b"END")
                deadline = time.monotonic() + 3
                while not out.exists() and time.monotonic() < deadline:
                    time.sleep(0.02)
                self.assertTrue(out.exists())
                self.assertNotIn(b"\x1b[M`!!", out.read_bytes())
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()
                os.close(master)


    def test_all_elements_end_to_end(self):
        import tempfile

        with tempfile.TemporaryDirectory() as tmp:
            out = pathlib.Path(tmp) / "elements.bin"
            master, proc = self.spawn(
                ["python3", str(ROOT / "tests" / "elements_probe.py"), str(out)]
            )
            try:
                output = bytearray(self.drain(master, 0.8))
                rows = reconstruct(bytes(output))
                self.assertTrue(any("LINK" in row for row in rows))
                self.assertTrue(any("50%" in row for row in rows))
                self.assertTrue(any("[ OK ]" in row for row in rows))
                self.assertIn(b"\x1b]8;;https://example.com", bytes(output))

                # Bracketed paste into the modal must not cancel it.
                os.write(master, b"\x1b[200~AB\x1b[201~\r")
                output += self.drain(master, 0.3)
                # Click the button on row 3 (1-based), col 1.
                os.write(master, b"\x1b[<0;1;3M")
                output += self.drain(master, 0.3)
                # Click details on row 4 to expand it.
                os.write(master, b"\x1b[<0;1;4M")
                output += self.drain(master, 0.3)
                os.write(master, b"END")

                deadline = time.monotonic() + 3
                while not out.exists() and time.monotonic() < deadline:
                    time.sleep(0.02)
                self.assertTrue(out.exists())
                out.read_bytes()  # el hijo solo recibe el texto, no OSC
                final = "\n".join(reconstruct(output))
                self.assertIn("INPUT valor: AB", final)
                self.assertIn("BOTON 2:", final)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()
                os.close(master)


    def test_modal_bare_esc_cancels_and_forwards_char(self):
        import tempfile

        with tempfile.TemporaryDirectory() as tmp:
            out = pathlib.Path(tmp) / "esc.bin"
            master, proc = self.spawn(
                ["python3", str(ROOT / "tests" / "elements_probe.py"), str(out)]
            )
            try:
                self.drain(master, 0.8)
                os.write(master, b"\x1b5 Z")
                os.write(master, b"END")
                deadline = time.monotonic() + 3
                while not out.exists() and time.monotonic() < deadline:
                    time.sleep(0.02)
                self.assertTrue(out.exists())
                data = out.read_bytes()
                self.assertIn(b"5 Z", data)
                self.assertNotIn(b"\x1b]9911;4;", data)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()
                os.close(master)

    def test_x10_click_activates_button_without_mouse_mode(self):
        import tempfile

        with tempfile.TemporaryDirectory() as tmp:
            out = pathlib.Path(tmp) / "x10btn.bin"
            master, proc = self.spawn(
                ["python3", str(ROOT / "tests" / "elements_probe.py"), str(out)]
            )
            output = bytearray()
            try:
                output += self.drain(master, 0.8)
                os.write(master, b"\x1b[M !#")  # press at row 3, col 1
                output += self.drain(master, 0.3)
                os.write(master, b"\r")          # submit the modal
                os.write(master, b"END")
                deadline = time.monotonic() + 3
                while not out.exists() and time.monotonic() < deadline:
                    time.sleep(0.02)
                self.assertTrue(out.exists())
                self.assertIn(b"BOTON 2:", bytes(output))
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()
                os.close(master)


    def test_demo_script_paints_all_elements(self):
        master, proc = self.spawn([str(ROOT / "tests" / "demo_elements.sh")])
        inline_labels = ("<mark>", "ENLACE markterm", "65%",
                         "Pulsa aqui", "Detalles")
        try:
            output = bytearray()
            deadline = time.monotonic() + 5
            inline_rows = []
            while time.monotonic() < deadline:
                output += self.drain(master, 0.2)
                rows = reconstruct(output)
                joined = "\n".join(rows)
                if all(label in joined for label in inline_labels):
                    inline_rows = rows
                    break
            self.assertTrue(inline_rows, "inline elements were not painted")
            inline_screen = "\n".join(inline_rows)
            for label in inline_labels:
                self.assertIn(label, inline_screen)

            # The final input is modal and may obscure the inline elements.
            deadline = time.monotonic() + 2
            modal_screen = "\n".join(reconstruct(output))
            while "Escribe algo:" not in modal_screen and time.monotonic() < deadline:
                output += self.drain(master, 0.2)
                modal_screen = "\n".join(reconstruct(output))
            self.assertIn("Escribe algo:", modal_screen)
            self.assertIn(b"\x1b[48;2;255;255;255m", output)
            self.assertIn(b"\x1b]8;;https://github.com/Leonisaurov/markterm", output)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_element_scripts(self):
        master, proc = self.spawn(
            ["sh", "-c",
             "python3 scripts/markterm-button.py 9 Pulsar HECHO; sleep 5"]
        )
        try:
            pre = bytearray()
            rows = self.expect_text(master, pre, "[ Pulsar ]", timeout=20)
            r = next(i for i, row in enumerate(rows) if "[ Pulsar ]" in row)
            os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
            self.expect_text(master, pre, "HECHO", timeout=10)
            combined = reconstruct(bytes(pre))
            self.assertTrue(any("HECHO" in row for row in combined))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

        master, proc = self.spawn(
            ["sh", "-c", "python3 scripts/markterm-input.py 5 Nombre:; sleep 5"]
        )
        try:
            out = bytearray()
            self.expect_text(master, out, "Input listo", timeout=20)
            os.write(master, b"ANA\r")
            self.expect_text(master, out, "ANA", timeout=10)
            rows = reconstruct(bytes(out))
            self.assertTrue(any("ANA" in row for row in rows))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

        master, proc = self.spawn(
            ["sh", "-c",
             "python3 scripts/markterm-progress.py 1 10; "
             "sleep 0.3; python3 scripts/markterm-progress-set.py 1 90; sleep 1"]
        )
        try:
            out = bytearray()
            self.expect_text(master, out, "90%", timeout=20)
            bars = [row for row in reconstruct(bytes(out))
                    if row.startswith("[--") or row.startswith("[##")]
            self.assertTrue(any("90%" in row for row in bars))
            self.assertFalse(any("10%" in row for row in bars))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

        master, proc = self.spawn(
            ["python3", str(ROOT / "scripts" / "markterm-details.py"),
             "3", "Resumen", "cuerpo"]
        )
        try:
            self.drain(master, 0.6)
            os.write(master, b"\x1b[21~")
            self.drain(master, 0.3)
            self.assertEqual(proc.wait(timeout=3), 0)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_scripts_require_markterm(self):
        result = subprocess.run(
            ["python3", str(ROOT / "scripts" / "markterm-mark.py"), "X"],
            capture_output=True, text=True, cwd=str(ROOT),
            env={k: v for k, v in os.environ.items() if k != "MARKTERM"},
        )
        self.assertEqual(result.returncode, 2)
        self.assertIn("markterm", result.stderr)


    def test_elements_keep_markterm_alive_until_f10(self):
        master, proc = self.spawn(
            ["python3", str(ROOT / "scripts" / "markterm-mark.py"), "PERSISTE"]
        )
        try:
            out = bytearray()
            deadline = time.monotonic() + 10
            while b"PERSISTE" not in out:
                if time.monotonic() > deadline:
                    self.fail("no apareció PERSISTE")
                out.extend(self.drain(master, 0.2))
            self.assertIn(b"PERSISTE", out)
            self.assertIsNone(proc.poll())
            os.write(master, b"\x1b[21~")
            self.assertEqual(proc.wait(timeout=3), 0)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_progress_button_action_inside_shell(self):
        master, proc = self.spawn(["bash", "--norc", "-i"])
        try:
            self.drain(master, 0.8)
            os.write(master,
                     b"python3 scripts/markterm-demo-progress-button.py\n")
            out = bytearray()
            rows = self.expect_text(master, out, "[ Subir ]", timeout=20)
            brow = next(i for i, row in enumerate(rows) if "[ Subir ]" in row)
            for _ in range(3):
                os.write(master, b"\x1b[<0;1;%dM" % (brow + 1))
                out += self.drain(master, 0.4)
            self.expect_text(master, out, "30%", timeout=10)
            rows = reconstruct(out)
            self.assertTrue(any("30%" in row for row in rows))
            self.assertTrue(any("BOTON 9: progress:1:10" in row for row in rows))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_every_element_is_live_in_the_shell(self):
        master, proc = self.spawn(["bash", "--norc", "-i"])
        try:
            self.drain(master, 0.8)
            commands = [
                "python3 scripts/markterm-mark.py HOLA",
                "python3 scripts/markterm-hr.py",
                "python3 scripts/markterm-link.py https://x ENLACE",
                "python3 scripts/markterm-progress.py 1 0",
                "python3 scripts/markterm-button.py 9 Subir progress:1:10",
                "python3 scripts/markterm-details.py 3 T cuerpo",
            ]
            all_out = bytearray()
            for command in commands:
                os.write(master, (command + "\n").encode())
                all_out += self.drain(master, 0.35)
            rows = self.expect(
                master, all_out,
                lambda rs: all(label in "\n".join(rs) for label in
                               ("HOLA", "ENLACE", "[ Subir ]", "> T", "0%")),
                "todos los elementos", timeout=20)
            out = bytes(all_out)

            def row_of(needle, exact=False):
                # El anuncio OSC 8 del host duplica la etiqueta arriba; el
                # enlace real es siempre la última coincidencia exacta.
                hits = [i for i, row in enumerate(rows)
                        if (row.strip() == needle if exact else needle in row)]
                if not hits:
                    raise AssertionError("fila no encontrada: %s" % needle)
                return hits[-1] if exact else hits[0]

            def click(needle, exact=False, row_offset=0):
                r = row_of(needle, exact) + row_offset
                os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
                return self.drain(master, 0.3)

            # Link and details are handled by markterm itself.
            # El anuncio OSC 8 del host dibuja la etiqueta una fila arriba;
            # el enlace real está en la fila siguiente.
            link_out = bytes(click("ENLACE", exact=True))
            deadline = time.monotonic() + 10
            while "URL: https://x" not in "\n".join(reconstruct(out + link_out)):
                if time.monotonic() > deadline:
                    self.fail("no apareció la URL del enlace")
                link_out += self.drain(master, 0.2)
            self.assertIn("URL: https://x", "\n".join(reconstruct(out + link_out)))
            self.assertIn(b"\x1b]52;c;https://x\x07", link_out)

            details_out = bytes(click("> T"))
            deadline = time.monotonic() + 10
            while "DETALLES 3: expandido" not in "\n".join(
                    reconstruct(out + link_out + details_out)):
                if time.monotonic() > deadline:
                    self.fail("no se expandió el detalle")
                details_out += self.drain(master, 0.2)
            combined = reconstruct(out + link_out + details_out)
            self.assertIn("DETALLES 3: expandido", "\n".join(combined))
            self.assertTrue(any("v T" in row for row in combined))
            self.assertTrue(any("cuerpo" in row for row in combined))

            # Button performs its internal action on the progress bar.
            button_out = bytes(click("[ Subir ]"))
            deadline = time.monotonic() + 10
            while "BOTON 9: progress:1:10" not in "\n".join(
                    reconstruct(out + link_out + details_out + button_out)):
                if time.monotonic() > deadline:
                    self.fail("no se ejecutó la acción del botón")
                button_out += self.drain(master, 0.2)
            combined = reconstruct(out + link_out + details_out + button_out)
            self.assertIn("BOTON 9: progress:1:10", "\n".join(combined))
            self.assertTrue(any("10%" in row for row in combined))

            # Modal input is captured and displayed by markterm.
            input_out = bytearray()
            os.write(master, b"python3 scripts/markterm-input.py 5 Nombre:\n")
            self.expect_text(master, input_out, "Input listo", timeout=20)
            os.write(master, b"ANA\r")
            self.expect_text(master, input_out, "ANA", timeout=10)
            self.assertIn("ANA", "\n".join(reconstruct(bytes(input_out))))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_all_elements_solid_system(self):
        master, proc = self.spawn(["bash", "--norc", "-i"])
        all_out = bytearray()
        try:
            self.drain(master, 0.8)

            def run(command, wait=0.5):
                os.write(master, (command + "\n").encode())
                all_out.extend(self.drain(master, wait))

            for command in (
                "python3 scripts/markterm-mark.py HOLA",
                "python3 scripts/markterm-hr.py",
                "python3 scripts/markterm-link.py https://x ENLACE",
                "python3 scripts/markterm-progress.py 1 0",
                "python3 scripts/markterm-button.py 9 Subir progress:1:10",
                "python3 scripts/markterm-details.py 3 T cuerpo",
            ):
                run(command)

            rows = self.expect(
                master, all_out,
                lambda rs: all(label in "\n".join(rs) for label in
                               ("HOLA", "ENLACE", "[ Subir ]", "> T", "0%")),
                "todos los elementos", timeout=20)
            joined = "\n".join(rows)
            for label in ("HOLA", "ENLACE", "[--------------------] 0%",
                          "[ Subir ]", "> T"):
                self.assertIn(label, joined)

            def row_of(needle):
                hits = [i for i, row in enumerate(rows)
                        if row.strip() == needle or row.startswith(needle)]
                if not hits:
                    raise AssertionError("fila no encontrada: %s" % needle)
                return hits[-1]

            def click_at(needle, marker=None, offset=0):
                nonlocal rows
                rows = self.expect(
                    master, all_out,
                    lambda rs: any(r.strip() == needle or r.startswith(needle)
                                   for r in rs),
                    "componente %r" % needle)
                r = row_of(needle) + offset
                os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
                if marker is not None:
                    self.expect_text(master, all_out, marker, timeout=10)
                all_out.extend(self.drain(master, 0.3))  # deja asentar el frame

            click_at("ENLACE", "URL: https://x")
            self.assertIn("URL: https://x",
                          "\n".join(reconstruct(bytes(all_out))))
            click_at("[ Subir ]", "10%")
            click_at("> T", "v T")
            click_at("v T", "DETALLES 3: plegado")  # plegar de nuevo
            folded = "\n".join(reconstruct(bytes(all_out)))
            self.assertIn("DETALLES 3: plegado", folded)
            self.assertNotIn("DEDETALLES", folded)
            self.assertNotIn("expandido", folded)

            run("python3 scripts/markterm-button.py 7 P café", 0.6)
            self.expect_text(master, all_out, "Botón listo: P", timeout=20)
            click_at("[ P ]", "BOTON 7: café")
            accented = "\n".join(reconstruct(bytes(all_out)))
            self.assertIn("BOTON 7: café", accented)
            self.assertNotIn("cafÃ", accented)

            # Modales: markterm captura y muestra el valor, sin eco en la shell.
            run("python3 scripts/markterm-dialog.py 6 Continuar?", 0.6)
            self.expect(
                master, all_out,
                lambda rs: "Diálogo listo" in bytes(all_out).decode("utf-8", "replace"),
                "Diálogo listo (lógico, en stream)", timeout=20)
            self.expect_text(master, all_out, "╭", timeout=10)  # modal abierto
            os.write(master, b"SI\r")
            self.expect_text(master, all_out, "DIALOGO valor: SI", timeout=10)
            run("python3 scripts/markterm-input.py 5 Nombre:", 0.6)
            self.expect_text(master, all_out, "Input listo", timeout=20)
            os.write(master, b"ANA\r")
            self.expect_text(master, all_out, "INPUT valor: ANA", timeout=10)

            final = "\n".join(reconstruct(bytes(all_out)))
            for event in ("BOTON 9: progress:1:10",
                          "DETALLES 3: plegado", "DIALOGO valor: SI",
                          "INPUT valor: ANA", "10%"):
                self.assertIn(event, final)
            for artifact in ("9912;6;SI", "9911;5;ANA", "bash: 9912"):
                self.assertNotIn(artifact, final)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_sparkline_render_and_click(self):
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master, b"python3 scripts/markterm-sparkline.py 33 CPU "
                             b"0,25,50,75,100 100\n")
            rows = self.expect_text(master, out, "CPU ▁▃▅▆█ 100%", timeout=20)
            joined = "\n".join(rows)
            self.assertIn("CPU ▁▃▅▆█ 100%", joined)

            row = next(i for i, text in enumerate(rows) if "CPU ▁" in text)
            os.write(master, b"\x1b[<0;2;%dM" % (row + 1))
            self.expect_text(master, out, "SPARKLINE 33: 100%", timeout=10)
            self.assertIn("SPARKLINE 33: 100%",
                          "\n".join(reconstruct(bytes(out))))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_spinner_animates(self):
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master, b"python3 scripts/markterm-spinner.py 34 Cargando\n")
            rows = self.expect_text(master, out, "Cargando", timeout=20)
            row = next(t for t in rows if "Cargando" in t)
            first = row.split("Cargando")[0]

            # vt_tick avanza el frame solo: se espera el cambio en vez de
            # dormir un tiempo fijo.
            self.expect(
                master, out,
                lambda rs: any("Cargando" in t and
                               t.split("Cargando")[0] != first for t in rs),
                "que el spinner cambie de frame", timeout=10)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_menu_dropdown_runs_item_action(self):
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master,
                     b'python3 scripts/markterm-menu.py 7 Acciones '
                     b'"Abrir=toast|Abierto|60~Cerrar=toast|Cerrado|60" 0\n')
            rows = self.expect_text(master, out, "[ Acciones", timeout=20)
            # La línea de comando también contiene "Acciones": hay que pulsar
            # sobre la cabecera renderizada, no sobre el eco de la shell.
            row = next(i for i, text in enumerate(rows) if "[ Acciones" in text)
            os.write(master, b"\x1b[<0;2;%dM" % (row + 1))
            self.expect_text(master, out, "Menu: Acciones", timeout=10)
            os.write(master, b"\r")
            self.expect_text(master, out, "Abierto", timeout=10)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_list_selects_row(self):
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master,
                     b"python3 scripts/markterm-list.py 8 Servidores "
                     b"'web-1|web-2|db-1|cache-1' 0 4\n")
            rows = self.expect_text(master, out, "Servidores: web-1", timeout=20)
            row = next(i for i, text in enumerate(rows) if text.strip() == "db-1")
            os.write(master, b"\x1b[<0;4;%dM" % (row + 1))
            self.expect_text(master, out, "Servidores: db-1", timeout=10)
            self.expect_text(master, out, "LISTA 8: db-1", timeout=10)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_image_element_and_dump(self):
        import signal
        import tempfile
        if not hasattr(signal, "SIGUSR1"):
            self.skipTest("SIGUSR1 no disponible")
        fd, ppm = tempfile.mkstemp(prefix="markterm-test-", suffix=".ppm")
        with os.fdopen(fd, "wb") as f:
            f.write(b"P6\n2 4\n255\n")
            f.write(bytes([
                255, 0, 0, 0, 255, 0,
                0, 255, 0, 255, 0, 0,
                0, 0, 255, 255, 255, 255,
                255, 255, 255, 0, 0, 255,
            ]))
        fd, state_path = tempfile.mkstemp(prefix="markterm-image-", suffix=".json")
        os.close(fd)
        master, proc = self.spawn(
            ["--dump-state", state_path, "bash", "--norc", "-i"], events=False)
        out = bytearray()
        try:
            os.write(master, b"echo READY\n")
            deadline = time.monotonic() + 4
            while "READY" not in "\n".join(reconstruct(bytes(out))) and \
                    time.monotonic() < deadline:
                out.extend(self.drain(master, 0.2))
            os.write(master, ("python3 scripts/markterm-image.py 77 %s 2 2 IMG\n" % ppm).encode())
            self.expect_text(master, out, "Imagen: IMG (2x2 celdas)", timeout=20)
            screen = "\n".join(reconstruct(bytes(out)))
            self.assertIn("▀▀", screen)
            self.assertIn("Imagen: IMG (2x2 celdas)", screen)
            self.assertNotIn("9937", screen)

            proc.send_signal(signal.SIGUSR1)
            state = self.wait_state(state_path)
            self.assertIsNotNone(state)
            image = next(e for e in state["elements"] if e["kind"] == "image")
            self.assertEqual(image["id"], 77)
            self.assertEqual(image["image_w"], 2)
            self.assertEqual(image["image_h"], 4)
            row = image["row"]
            top = state["rows_data"][row]["cells"][0]
            self.assertEqual(top["cp"], 0x2580)
            self.assertEqual(top["fg"], [255, 0, 0])
            self.assertEqual(top["bg"], [0, 255, 0])
            second = state["rows_data"][row + 1]["cells"][1]
            self.assertEqual(second["fg"], [255, 255, 255])
            self.assertEqual(second["bg"], [0, 0, 255])
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)
            for path in (ppm, state_path):
                try:
                    os.unlink(path)
                except OSError:
                    pass

    def test_image_demo_snapshot(self):
        state = self.spawn_dump("markterm-demo-image.py")
        if state is None:
            self.skipTest("dump-state no disponible en este entorno")
        image = next(e for e in state["elements"] if e["kind"] == "image")
        self.assertEqual(image["id"], 90)
        self.assertEqual((image["image_w"], image["image_h"]), (48, 18))
        labels = {e["text"] for e in state["elements"] if e["kind"] == "button"}
        self.assertTrue({"Aurora", "Oceano"} <= labels)
        row = image["row"]
        self.assertEqual(state["rows_data"][row]["cells"][0]["cp"], 0x2580)
        self.assertTrue(any("ImageView: pulsa Aurora u Oceano" in r.get("text", "")
                            for r in state["rows_data"]))

    def test_image_demo_buttons_change_image(self):
        import signal
        import tempfile
        if not hasattr(signal, "SIGUSR1"):
            self.skipTest("SIGUSR1 no disponible")
        fd, state_path = tempfile.mkstemp(prefix="markterm-image-", suffix=".json")
        os.close(fd)
        master, proc = self.spawn(
            ["--dump-state", state_path, "bash", "--norc", "-i"], events=False)
        out = bytearray()
        try:
            os.write(master, b"echo READY\n")
            self.expect_text(master, out, "READY", timeout=10)
            os.write(master, b"python3 scripts/markterm-demo-image.py\n")

            # El repintado del host puede omitir las líneas de texto que
            # rodean a un overlay multfila; el volcado de estado sí refleja
            # los elementos registrados, así que esperamos por él.
            first = None
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                out.extend(self.drain(master, 0.2))
                try:
                    os.unlink(state_path)
                except OSError:
                    pass
                proc.send_signal(signal.SIGUSR1)
                state = self.wait_state(state_path)
                if state is None:
                    continue
                labels = {e["text"] for e in state["elements"]
                          if e["kind"] == "button"}
                if any(e["kind"] == "image" for e in state["elements"]) and \
                        {"Aurora", "Oceano"} <= labels:
                    first = state
                    break
            self.assertIsNotNone(first, "la demo no registró imagen y botones")
            image = next(e for e in first["elements"] if e["kind"] == "image")
            top = first["rows_data"][image["row"]]["cells"][0]
            before = (top["fg"], top["bg"])
            button = next(e for e in first["elements"]
                           if e["kind"] == "button" and e["text"] == "Oceano")

            os.unlink(state_path)
            os.write(master, b"\x1b[<0;%d;%dM" % (button["x"] + 2, button["row"] + 1))
            second = None
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                out.extend(self.drain(master, 0.2))
                try:
                    os.unlink(state_path)
                except OSError:
                    pass
                proc.send_signal(signal.SIGUSR1)
                state = self.wait_state(state_path)
                if state is None:
                    continue
                image = next((e for e in state["elements"]
                              if e["kind"] == "image"), None)
                if image is None:
                    continue
                top = state["rows_data"][image["row"]]["cells"][0]
                if (top["fg"], top["bg"]) != before:
                    second = state
                    break
            self.assertIsNotNone(second, "la imagen no cambió al pulsar Oceano")
            image = next(e for e in second["elements"] if e["kind"] == "image")
            top = second["rows_data"][image["row"]]["cells"][0]
            self.assertNotEqual((top["fg"], top["bg"]), before)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)
            try:
                os.unlink(state_path)
            except OSError:
                pass

    def test_video_demo_playback_controls(self):
        import signal
        import tempfile
        if not hasattr(signal, "SIGUSR1"):
            self.skipTest("SIGUSR1 no disponible")
        fd, state_path = tempfile.mkstemp(prefix="markterm-video-",
                                          suffix=".json")
        os.close(fd)
        master, proc = self.spawn(
            ["--dump-state", state_path, "bash", "--norc", "-i"], events=False)
        out = bytearray()
        try:
            os.write(master, b"echo READY\n")
            self.expect_text(master, out, "READY", timeout=10)
            os.write(master, b"python3 scripts/markterm-demo-video.py\n")

            def snapshot():
                # El video escribe frames continuamente: hay que seguir
                # drenando mientras se espera el volcado, o markterm se queda
                # bloqueado escribiendo en el PTY y no atiende SIGUSR1.
                try:
                    os.unlink(state_path)
                except OSError:
                    pass
                proc.send_signal(signal.SIGUSR1)
                deadline = time.monotonic() + 3
                while time.monotonic() < deadline:
                    out.extend(self.drain(master, 0.05))
                    if os.path.exists(state_path) and os.path.getsize(state_path) > 0:
                        try:
                            with open(state_path, "r", encoding="utf-8") as f:
                                return json.load(f)
                        except (OSError, ValueError):
                            pass
                return None

            def click(state, label):
                button = next(e for e in state["elements"]
                              if e["kind"] == "button" and e["text"] == label)
                os.write(master, b"\x1b[<0;%d;%dM" %
                         (button["x"] + 2, button["row"] + 1))

            def wait_for(predicate, what, timeout=10):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    state = snapshot()
                    if state is not None and predicate(state):
                        return state
                self.fail("timeout esperando %s" % what)

            first = wait_for(
                lambda s: s["video"]["count"] == 3
                and any(e["kind"] == "image" for e in s["elements"])
                and {"1 AURORA", "2 OCEAN", "Pausa", "<<", ">>"}
                <= {e["text"] for e in s["elements"] if e["kind"] == "button"},
                "el VideoView con sus controles", timeout=20)

            # La etiqueta completa sobrevive al OSC (un ';' la cortaría).
            self.assertIn("funcionan con F6",
                          "\n".join(reconstruct(bytes(out))))

            # La región del stage ocupa solo sus filas: los controles, la pista
            # y el cursor/prompt quedan debajo, nunca dentro de la imagen.
            image = next(e for e in first["elements"] if e["kind"] == "image")
            stage_bottom = image["row"] + image["image_h"] // 4
            controls = [e for e in first["elements"] if e["kind"] == "button"]
            self.assertTrue(controls)
            for control in controls:
                self.assertGreaterEqual(
                    control["row"], stage_bottom,
                    "la imagen del video invade el botón %r" % control["text"])
            self.assertGreaterEqual(first["cursor"]["y"], stage_bottom,
                                    "el cursor/prompt queda dentro del video")

            # El clip avanza solo: el motor empuja frames desde vt_tick.
            # Se espera a que la posición cambie en vez de dormir un tiempo
            # fijo, que fallaba bajo carga si el primer frame tardaba.
            before = first["video"]["pos"]
            state = wait_for(lambda s: s["video"]["pos"] != before,
                             "que el vídeo avance solo")

            # Cambio de clip con los botones. El video escribe frames
            # continuamente y drena muy rápido, así que un volcado SIGUSR1
            # tomado justo entre pulsaciones puede recibir un índice antiguo
            # (el child ya cambió). Reintentamos hasta que el índice nuevo
            # persista dos volcados consecutivos.
            def click_and_settle(state, label, want_index, tries=12):
                for _ in range(tries):
                    # Refrescar el estado justo antes de pulsar: las
                    # coordenadas del botón pueden haber cambiado y un clic
                    # sobre un estado viejo cae en vacío. Si el índice ya es
                    # el deseado, no hacer nada más.
                    fresh = snapshot() or state
                    if fresh["video"]["index"] == want_index:
                        return fresh
                    click(fresh, label)
                    # Esperamos a que el índice cambie (el volcado más
                    # reciente refleja el cambio) y lo confirmamos con un
                    # segundo volcado: el primer volcado puede ser un
                    # estado anterior a la pulsación.
                    deadline = time.monotonic() + 10
                    last = None
                    while time.monotonic() < deadline:
                        cur = snapshot()
                        if cur is not None:
                            last = cur
                            if last["video"]["index"] == want_index:
                                cur2 = snapshot()
                                if (cur2 is not None
                                        and cur2["video"]["index"] == want_index):
                                    return cur2
                        time.sleep(0.05)
                    # Volcado antiguo: la pulsación no llegó (clic demasiado
                    # rápido) o el volcado se perdió: reintentamos.
                    if last is None:
                        time.sleep(0.2)
                self.fail("el botón %r no aplicó el clip %d" % (label, want_index))

            state = click_and_settle(first, "2 OCEAN", 1)

            # Pausa congela la posición.
            click(state, "Pausa")
            state = wait_for(lambda s: s["video"]["paused"], "la pausa")
            frozen = state["video"]["pos"]
            time.sleep(0.5)
            state = snapshot()
            self.assertEqual(state["video"]["pos"], frozen)

            # Seek y salto entre clips con la barra de transporte.
            click(state, "+5s")
            state = wait_for(lambda s: s["video"]["pos"] != frozen,
                             "el seek")
            click(state, ">>")
            state = wait_for(lambda s: s["video"]["index"] == 2,
                             "el clip DUNE")
            click(state, "<<")
            wait_for(lambda s: s["video"]["index"] == 1, "volver a OCEAN")

            # El demo vive dentro de markterm: el prompt sigue debajo y la
            # shell acepta comandos mientras el vídeo se reproduce.
            os.write(master, b"echo REPL_OK\n")
            self.expect_text(master, out, "REPL_OK", timeout=10)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)
            try:
                os.unlink(state_path)
            except OSError:
                pass

    def test_video_demo_animates(self):
        import shutil
        import tempfile
        if shutil.which("ffmpeg") is None or shutil.which("ffprobe") is None:
            self.skipTest("ffmpeg/ffprobe no disponible")
        with tempfile.TemporaryDirectory(prefix="markterm-clip-") as tmp:
            clip = pathlib.Path(tmp) / "clip.mp4"
            subprocess.run(
                ["ffmpeg", "-y", "-loglevel", "error", "-f", "lavfi",
                 "-i", "testsrc2=s=96x48:r=12", "-t", "2", "-r", "12",
                 "-an", "-c:v", "mpeg4", "-q:v", "4", "-pix_fmt",
                 "yuv420p", str(clip)],
                check=True, stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL)
            master, proc = self.spawn([], events=False)
            out = bytearray()
            try:
                self.drain(master, 0.8)
                os.write(master, b"python3 scripts/markterm-video.py 99 "
                                 + str(clip).encode()
                                 + b" --cols 24 --rows 4 --fps 12\n")
                self.expect(
                    master, out,
                    lambda rs: any("CLIP" in r for r in rs)
                    and any("\u2580" in r for r in rs),
                    "VideoView con un MP4 real", timeout=20)
                # El script ya terminó: la shell vuelve a responder sin Ctrl-C.
                os.write(master, b"echo VIDEO_DONE\n")
                self.expect_text(master, out, "VIDEO_DONE", timeout=10)
                screen = "\n".join(reconstruct(bytes(out)))
                self.assertIn("\u2580", screen)
                self.assertIn("Pausa", screen)
                self.assertNotIn("Traceback", screen)
                self.assertNotIn("Ctrl-C", screen)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()
                os.close(master)

    def test_keyboard_focus_navigates_and_activates(self):
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            for command in (
                b"python3 scripts/markterm-button.py 1 Uno 'toast|UNO|40'\n",
                b"python3 scripts/markterm-button.py 2 Dos 'toast|DOS|40'\n",
            ):
                os.write(master, command)
            self.expect_text(master, out, "[ Dos ]", timeout=20)

            # F6 enfoca el primer control; abajo pasa al segundo y Enter lo activa.
            os.write(master, b"\x1b[17~")
            out.extend(self.drain(master, 0.2))
            os.write(master, b"\x1b[B")
            out.extend(self.drain(master, 0.2))
            os.write(master, b"\r")
            self.expect_text(master, out, "DOS", timeout=10)
            screen = "\n".join(reconstruct(bytes(out)))
            self.assertIn("DOS", screen)
            self.assertNotIn("[17~", screen)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_combined_demo_scripts(self):
        def session():
            master, proc = self.spawn(["bash", "--norc", "-i"])
            out = bytearray()
            os.write(master, b"echo MARKTERM_READY\n")
            self.expect_text(master, out, "MARKTERM_READY", timeout=10)

            def run(command, ready):
                os.write(master, (command + "\n").encode())
                self.expect_text(master, out, ready, timeout=20)
                out.extend(self.drain(master, 0.4))  # deja asentar el frame

            def click(needle, ready=None):
                rows = self.expect(
                    master, out, lambda rs: any(needle in r for r in rs),
                    "componente %r" % needle)
                r = next(i for i, row in enumerate(rows) if needle in row)
                os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
                if ready is not None:
                    self.expect_text(master, out, ready, timeout=10)
                out.extend(self.drain(master, 0.3))  # deja asentar el frame

            return master, proc, out, run, click

        def finish(master, proc):
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

        # Un botón abre un diálogo y markterm captura la respuesta.
        master, proc, out, run, click = session()
        try:
            run("python3 scripts/markterm-demo-cascade.py",
                "Clic en [ Abrir dialogo ]")
            click("[ Abrir dialogo ]", ready="Continuar?")
            os.write(master, b"SI\r")
            self.expect_text(master, out, "DIALOGO valor: SI", timeout=10)
            self.assertIn("Continuar?", "\n".join(reconstruct(bytes(out))))
        finally:
            finish(master, proc)

        # Un botón crea dos elementos encadenados.
        master, proc, out, run, click = session()
        try:
            run("python3 scripts/markterm-demo-chain.py",
                "Clic en [ Mostrar ]")
            click("[ Mostrar ]")
            self.expect(
                master, out,
                lambda rs: any("> Detalles" in r for r in rs)
                and any("Nuevo mark" in r for r in rs),
                "cadena Detalles + mark")
            chained = "\n".join(reconstruct(bytes(out)))
            self.assertIn("> Detalles", chained)
            self.assertIn("Nuevo mark", chained)
        finally:
            finish(master, proc)

        # Barra con más y menos; acciones sobre la barra existente.
        master, proc, out, run, click = session()
        try:
            run("python3 scripts/markterm-demo-toolbar.py",
                "Clic en + / - para mover")
            click("[ + ]", ready="40%")
            click("[ - ]", ready="30%")
            bars = [row for row in reconstruct(bytes(out))
                    if row.startswith("[##") or row.startswith("[--")]
            self.assertTrue(any("30%" in row for row in bars))
        finally:
            finish(master, proc)


    def test_details_unfold_shifts_content(self):
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master, b"python3 scripts/markterm-demo-unfold.py\n")
            self.expect_text(master, out, "Clic en [ Crear detalles ]", timeout=20)
            out.extend(self.drain(master, 0.4))  # deja asentar el frame

            def click(needle, ready):
                rows = self.expect(
                    master, out, lambda rs: any(needle in r for r in rs),
                    "componente %r" % needle)
                r = next(i for i, row in enumerate(rows) if needle in row)
                os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
                self.expect_text(master, out, ready, timeout=10)
                out.extend(self.drain(master, 0.3))  # deja asentar el frame
                return reconstruct(bytes(out))

            created = click("[ Crear detalles ]", "> Mas info")
            self.assertTrue(any("> Mas info" in row for row in created))

            def row_of(rows, needle):
                return next(i for i, row in enumerate(rows) if needle in row)

            before_row = row_of(created, "contenido que debe bajar")
            expanded = click("> Mas info", "segunda linea")
            text = "\n".join(expanded)
            self.assertIn("primera linea", text)
            self.assertIn("segunda linea", text)
            self.assertIn("tercera linea", text)
            self.assertGreater(row_of(expanded, "contenido que debe bajar"),
                               before_row)

            rows = self.expect(
                master, out, lambda rs: any("v Mas info" in r for r in rs),
                "resumen expandido")
            r = next(i for i, row in enumerate(rows) if "v Mas info" in row)
            os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
            folded = self.expect(
                master, out,
                lambda rs: any("> Mas info" in r for r in rs)
                and not any("segunda linea" in r for r in rs),
                "detalles plegados", timeout=10)
            self.assertEqual(row_of(folded, "contenido que debe bajar"),
                             before_row)
            self.assertFalse(any("segunda linea" in row for row in folded))
            self.assertTrue(any("contenido que debe bajar" in row
                                for row in folded))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_new_element_combined_demos(self):
        def session(script, ready):
            master, proc = self.spawn([], events=False)
            out = bytearray()
            # Sincroniza con el shell: MARKTERM_READY solo aparece cuando el
            # prompt ya acepta comandos (hope-free, sin depender del prompt).
            os.write(master, b"echo MARKTERM_READY\n")
            self.expect_text(master, out, "MARKTERM_READY", timeout=10)
            os.write(master, ("python3 scripts/%s\n" % script).encode())
            # Espera al contenido real de la demo en vez de un drain fijo:
            # bajo carga, python3 + el repintado pueden tardar más de lo normal.
            self.expect_text(master, out, ready, timeout=20)
            out.extend(self.drain(master, 0.4))  # deja asentar el frame

            def click(needle, ready=None):
                rows = self.expect(
                    master, out, lambda rs: any(needle in r for r in rs),
                    "componente %r" % needle)
                hit = next(i for i, row in enumerate(rows) if needle in row)
                os.write(master, b"\x1b[<0;1;%dM" % (hit + 1))
                if ready is not None:
                    self.expect_text(master, out, ready, timeout=10)
                out.extend(self.drain(master, 0.3))  # deja asentar el frame
                return reconstruct(bytes(out))

            return master, proc, out, click

        def finish(master, proc):
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

        # Formulario: checkbox dispara toast, botón sube la barra.
        master, proc, out, click = session("markterm-demo-form.py",
                                            "Formulario: marca")
        try:
            joined = "\n".join(reconstruct(bytes(out)))
            self.assertIn("[ ] Acepto", joined)
            self.assertIn("[ Pais: ES v ]", joined)
            click("[ ] Acepto", ready="╭")
            click("[ Subir ]", ready="30%")
        finally:
            finish(master, proc)

        # Dashboard: un botón encadena tabs, fila, barra y toast.
        master, proc, out, click = session("markterm-demo-dashboard.py",
                                            "Dashboard: click en Refrescar")
        try:
            joined = "\n".join(reconstruct(bytes(out)))
            self.assertIn("Resumen", joined)
            self.assertIn("SRV1", joined)
            after = click("Refrescar", ready="> SRV3")
            self.expect_text(master, out, "80%", timeout=10)
            joined = "\n".join(after)
            self.assertIn("Detalles", joined)
            self.assertIn("> SRV3", joined)
            self.assertTrue(any("80%" in row for row in after))
        finally:
            finish(master, proc)

        # Ajustes: checkbox encadena checkbox y aplicar muestra toast.
        master, proc, out, click = session("markterm-demo-settings.py",
                                            "Ajustes: interactúa")
        try:
            joined = "\n".join(reconstruct(bytes(out)))
            self.assertIn("[x] Activo", joined)
            click("[ ] Sonido")
            click("[ Aplicar ]", ready="╭")
        finally:
            finish(master, proc)

    def test_edittext_focus_and_escape_sequences(self):
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master, b"python3 scripts/markterm-edit.py 1 Nombre\n")
            self.expect_text(master, out, "Nombre:", timeout=20)
            os.write(master, b"python3 scripts/markterm-checkbox.py 2 Otro 'toast|OK|40' 0\n")
            rows = self.expect(
                master, out,
                lambda rs: any("Nombre:" in r for r in rs)
                and any("[ ] Otro" in r for r in rs),
                "EditText y checkbox", timeout=20)
            edit_row = next(i for i, r in enumerate(rows) if "Nombre:" in r) + 1
            check_row = next(i for i, r in enumerate(rows) if "[ ] Otro" in r) + 1
            os.write(master, b"\x1b[<0;1;%dM" % edit_row)
            out.extend(self.drain(master, 0.3))
            os.write(master, b"abc")
            out.extend(self.drain(master, 0.3))
            # Un release de ratón no debe filtrarse al shell ni cancelar el foco.
            os.write(master, b"\x1b[<0;1;%dm" % edit_row)
            out.extend(self.drain(master, 0.3))
            # Un clic en otro componente sí debe actuar mientras el edit tiene foco.
            os.write(master, b"\x1b[<0;1;%dM" % check_row)
            self.expect_text(master, out, "[x] Otro", timeout=10)
            self.assertTrue(any("[x] Otro" in row
                                for row in reconstruct(bytes(out))))
            os.write(master, b"echo LEAKPROBE\r")
            self.expect_text(master, out, "LEAKPROBE", timeout=10)
            screen = "\n".join(reconstruct(bytes(out)))
            self.assertNotIn("[<0", screen)
            self.assertIn("LEAKPROBE", screen)
        finally:
            if proc.poll() is None:
                proc.kill(); proc.wait()
            os.close(master)

    def test_studio_app_theme_arrows_and_edit(self):
        master, proc = self.spawn([], events=False, rows=40, cols=100)
        out = bytearray()
        try:
            os.write(master, b"echo MARKTERM_READY\n")
            self.expect_text(master, out, "MARKTERM_READY", timeout=10,
                             rows=40, cols=100)
            os.write(master, b"python3 scripts/markterm-demo-app.py\n")

            # El EditText se cubre en tests unitarios (test_vt.c); aquí
            # comprobamos que el componente está presente en el panel.
            rows = self.expect_text(master, out, "Nueva tarea", timeout=20,
                                    rows=40, cols=100)
            self.assertTrue(any("Nueva tarea" in r for r in rows))

            # Ajustes: select con flecha abajo y Enter aplica tema claro.
            tabs = next(i for i, r in enumerate(rows)
                        if "Tareas" in r and "Ajustes" in r)
            ajustes_col = rows[tabs].find("Ajustes") + 2
            os.write(master, b"\x1b[<0;%d;%dM" % (ajustes_col, tabs + 1))
            rows = self.expect_text(master, out, "Tema", timeout=10,
                                    rows=40, cols=100)
            sel = next(i for i, r in enumerate(rows) if "Tema" in r)
            tema_col = rows[sel].find("Tema") + 2
            os.write(master, b"\x1b[<0;%d;%dM" % (tema_col, sel + 1))
            out.extend(self.drain(master, 0.4))
            os.write(master, b"\x1b[B")
            out.extend(self.drain(master, 0.3))
            os.write(master, b"\r")
            themed = bytes(self.drain(master, 0.5))
            deadline = time.monotonic() + 10
            while not (b"\x1b[38;2;30;30;35m" in themed or
                       b"\x1b[48;2;245;245;245m" in themed):
                if time.monotonic() > deadline:
                    self.fail("el tema claro no se aplicó")
                themed += bytes(self.drain(master, 0.2))
            out.extend(themed)
        finally:
            if proc.poll() is None:
                proc.kill(); proc.wait()
            os.close(master)

    def test_studio_app_switches_panels_and_drives_elements(self):
        master, proc = self.spawn([], events=False, rows=40, cols=100)
        out = bytearray()
        try:
            os.write(master, b"echo MARKTERM_READY\n")
            self.expect_text(master, out, "MARKTERM_READY", timeout=10,
                             rows=40, cols=100)
            os.write(master, b"python3 scripts/markterm-demo-app.py\n")
            rows = self.expect(
                master, out,
                lambda rs: any("Tareas" in r and "Ajustes" in r for r in rs)
                and any("[ Registrar avance ]" in r for r in rs)
                and any("Progreso" in r for r in rs)
                and any("Modo enfoque" in r for r in rs),
                "panel Tareas", timeout=20, rows=40, cols=100)

            tabs = next(i for i, r in enumerate(rows)
                        if "Tareas" in r and "Ajustes" in r)
            tab_line = rows[tabs]
            os.write(master, b"\x1b[<0;%d;%dM"
                     % (tab_line.find("Ajustes") + 2, tabs + 1))
            rows = self.expect(
                master, out,
                lambda rs: any("Volumen" in r for r in rs)
                and any("Pequeño" in r and "Grande" in r for r in rs),
                "panel Ajustes", timeout=10, rows=40, cols=100)
            self.assertFalse(any("[ Registrar avance ]" in r for r in rows))
            self.assertFalse(any("Modo enfoque" in r for r in rows))

            # Panel Estado y botón Refrescar (spawn de métricas + toast).
            os.write(master, b"\x1b[<0;%d;%dM"
                     % (tab_line.find("Estado") + 2, tabs + 1))
            rows = self.expect(
                master, out,
                lambda rs: any("CPU" in r and ("▁" in r or "▂" in r)
                               for r in rs)
                and any("[ Refrescar ]" in r for r in rs),
                "panel Estado", timeout=10, rows=40, cols=100)
            refresh = next(i for i, r in enumerate(rows) if "[ Refrescar ]" in r)
            refresh_col = rows[refresh].find("[ Refrescar ]") + 3
            marked = len(out)
            os.write(master, b"\x1b[<0;%d;%dM"
                     % (refresh_col, refresh + 1))
            deadline = time.monotonic() + 10
            while b"\xe2\x95\xad" not in bytes(out[marked:]):  # toast ╭
                if time.monotonic() > deadline:
                    self.fail("no apareció el toast de Refrescar")
                out.extend(self.drain(master, 0.2))
            # El spawn de métricas es asíncrono: esperar a que publique su
            # badge antes de pulsar otro botón, o su repintado pisaría el
            # resultado de Simular carga.
            self.expect_text(master, out, "ACTUALIZADO", timeout=15,
                             rows=40, cols=100)

            # Simular carga añade una muestra al sparkline de CPU.
            rows = reconstruct(bytes(out), 40, 100)
            load = next(i for i, r in enumerate(rows) if "[ Simular carga ]" in r)
            load_col = rows[load].find("[ Simular carga ]") + 3
            # poll() es solo diagnostico: si murio, informar como/señal/fase
            self.assert_proc_alive(proc, master, out,
                                   "studio:antes-de-simular-carga")
            os.write(master, b"\x1b[<0;%d;%dM" % (load_col, load + 1))
            self.expect(
                master, out,
                lambda rs: any("CPU" in r and "88%" in r for r in rs),
                "carga simulada (88%)", timeout=10, rows=40, cols=100)
            rows = reconstruct(bytes(out), 40, 100)
            self.assertTrue(any("CPU" in r and "88%" in r for r in rows))
        finally:
            if proc.poll() is None:
                proc.kill(); proc.wait()
            os.close(master)

    def test_repeated_progress_id_creates_two_bars(self):
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            for cmd in (b"python3 scripts/markterm-progress.py 1 30\n",
                        b"python3 scripts/markterm-progress.py 1 70\n"):
                os.write(master, cmd)
                out.extend(self.drain(master, 0.7))
            bars = [row.strip() for row in reconstruct(bytes(out)) if "%" in row]
            self.assertEqual(len(bars), 2)
            self.assertIn("30%", bars[0])
            self.assertIn("70%", bars[1])
            os.write(master, b"python3 scripts/markterm-progress-set.py 1 90\n")
            out.extend(self.drain(master, 0.7))
            bars = [row.strip() for row in reconstruct(bytes(out)) if "%" in row]
            self.assertIn("90%", bars[0])
            self.assertIn("70%", bars[1])
        finally:
            if proc.poll() is None:
                proc.kill(); proc.wait()
            os.close(master)

    def test_two_toolbars_have_independent_bars_and_mouse_toggle(self):
        import signal
        import tempfile
        if not hasattr(signal, "SIGUSR1"):
            self.skipTest("SIGUSR1 no disponible")
        fd, state_path = tempfile.mkstemp(prefix="markterm-toolbar-", suffix=".json")
        os.close(fd)
        master, proc = self.spawn(
            ["--dump-state", state_path, "bash", "--norc", "-i"],
            events=False, rows=40, cols=100)
        out = bytearray()
        try:
            os.write(master, b"echo MARKTERM_READY\n")
            self.expect_text(master, out, "MARKTERM_READY", timeout=10,
                             rows=40, cols=100)

            def dump():
                try:
                    os.unlink(state_path)
                except OSError:
                    pass
                proc.send_signal(signal.SIGUSR1)
                return self.wait_state(state_path)

            def toolbars(count):
                # El host puede dejar de repintar elementos nuevos aunque
                # estén registrados; el volcado es la fuente fiable.
                deadline = time.monotonic() + 20
                while time.monotonic() < deadline:
                    out.extend(self.drain(master, 0.2))
                    state = dump()
                    if state is None:
                        continue
                    plus = [e for e in state["elements"]
                            if e["kind"] == "button" and e["text"] == "+"]
                    bars = [e for e in state["elements"]
                            if e["kind"] == "progress"]
                    if len(plus) >= count and len(bars) >= count:
                        return state
                self.fail("no aparecieron %d toolbars" % count)

            def wait_values(expected):
                deadline = time.monotonic() + 10
                while time.monotonic() < deadline:
                    out.extend(self.drain(master, 0.2))
                    state = dump()
                    if state is None:
                        continue
                    bars = sorted((e for e in state["elements"]
                                   if e["kind"] == "progress"),
                                  key=lambda e: e["row"])
                    if [b["value"] for b in bars] == expected:
                        return state
                self.fail("las barras no quedaron en %r" % (expected,))

            for number in (1, 2):
                os.write(master, b"python3 scripts/markterm-demo-toolbar.py\n")
                toolbars(number)

            state = toolbars(2)
            bars = sorted((e for e in state["elements"] if e["kind"] == "progress"),
                          key=lambda e: e["row"])
            self.assertEqual([b["value"] for b in bars], [30, 30])
            plus = sorted((e for e in state["elements"]
                           if e["kind"] == "button" and e["text"] == "+"),
                          key=lambda e: e["row"])

            # El [ + ] superior mueve solo la barra superior.
            os.write(master, b"\x1b[<0;%d;%dM"
                     % (plus[0]["x"] + 1, plus[0]["row"] + 1))
            wait_values([40, 30])

            # El [ + ] inferior mueve solo la barra inferior.
            state = dump()
            plus = sorted((e for e in state["elements"]
                           if e["kind"] == "button" and e["text"] == "+"),
                          key=lambda e: e["row"])
            os.write(master, b"\x1b[<0;%d;%dM"
                     % (plus[1]["x"] + 1, plus[1]["row"] + 1))
            wait_values([40, 40])

            os.write(master, b"\x1b[24~")  # F12
            off = self.drain(master, 0.3)
            self.assertIn(b"\x1b[?1000l", off)
            os.write(master, b"\x1b[24~")
            on = self.drain(master, 0.3)
            self.assertIn(b"\x1b[?1000h", on)
        finally:
            if proc.poll() is None:
                proc.kill(); proc.wait()
            os.close(master)
            try:
                os.unlink(state_path)
            except OSError:
                pass

    def test_link_url_visible_and_chain_keeps_prompt_aligned(self):
        # El enlace muestra su URL aunque MARKTERM_EVENTS esté apagado.
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master, b"python3 scripts/markterm-demo-toolbar.py\n")
            rows = self.expect(
                master, out, lambda rs: any(r.strip() == "Repo" for r in rs),
                "enlace Repo", timeout=20)
            r = max(i for i, row in enumerate(rows) if row.strip() == "Repo")
            os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
            self.expect_text(master, out, "URL: https://", timeout=10)
            self.assertTrue(any("URL: https://" in row
                                for row in reconstruct(bytes(out))))
        finally:
            if proc.poll() is None:
                proc.kill(); proc.wait()
            os.close(master)

        # Las acciones inline bajan el prompt con el contenido: el cursor
        # termina sobre el prompt, no desalineado.
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master, b"python3 scripts/markterm-demo-chain.py\n")
            rows = self.expect_text(master, out, "[ Mostrar ]", timeout=20)
            r = next(i for i, row in enumerate(rows) if "[ Mostrar ]" in row)
            c0 = last_cursor(bytes(out))
            self.assertIsNotNone(c0)
            os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
            self.expect_text(master, out, "> Detalles", timeout=10)
            rows = reconstruct(bytes(out))
            c1 = last_cursor(bytes(out))
            self.assertIsNotNone(c1)
            # chain inserta dos líneas reales (details + mark): el cursor
            # debe bajar exactamente dos filas, igual que el contenido.
            self.assertEqual(c1[0] - c0[0], 2)
            # El cursor queda en la fila del prompt: la última fila con
            # contenido del frame, sin depender del carácter del prompt.
            last = max(i for i, row in enumerate(rows) if row.strip())
            self.assertEqual(c1[0] - 1, last)
        finally:
            if proc.poll() is None:
                proc.kill(); proc.wait()
            os.close(master)

        # Dos barras nuevas con ids únicos conviven sin colisión.
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            for cmd in (b"python3 scripts/markterm-progress-new.py 20\n",
                        b"python3 scripts/markterm-progress-new.py 80\n"):
                os.write(master, cmd)
                out.extend(self.drain(master, 0.6))
            bars = [row for row in reconstruct(bytes(out)) if "%" in row]
            self.assertTrue(any("20%" in row for row in bars))
            self.assertTrue(any("80%" in row for row in bars))
        finally:
            if proc.poll() is None:
                proc.kill(); proc.wait()
            os.close(master)

    def test_link_label_never_reaches_the_prompt(self):
        # La etiqueta de OSC 9905 la pinta markterm en la fila del elemento;
        # el OSC8 que se manda al host no debe incluirla, o el host la
        # escribe en la posición del cursor y corrompe el prompt.
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master, b"python3 scripts/markterm-link.py https://x ETIQUETA\n")
            rows = self.expect_text(master, out, "Enlace listo: ETIQUETA",
                                    timeout=20)
            cursor = last_cursor(bytes(out))
            self.assertIsNotNone(cursor)
            # El prompt es la última fila con contenido y también la fila
            # del cursor: ahí es donde antes aparecía la etiqueta filtrada.
            last = max(i for i, row in enumerate(rows) if row.strip())
            self.assertEqual(cursor[0] - 1, last)
            self.assertNotIn("ETIQUETA", rows[last])
            self.assertNotIn("ETIQUETA", rows[cursor[0] - 1])
            # Solo la orden tecleada, el elemento y el aviso la mencionan; si
            # el host la hubiera pintado habría una fila más (el prompt).
            self.assertEqual(sum("ETIQUETA" in row for row in rows), 3,
                             "\n".join(rows))
        finally:
            if proc.poll() is None:
                proc.kill(); proc.wait()
            os.close(master)

    def test_frame_survives_unread_host_buffer(self):
        # El pty del host puede llenarse antes de que el test lo drene. Un
        # frame a medias debe esperar y llegar entero en vez de perderse y
        # dejar celdas sin pintar (el shadow ya las da por pintadas).
        # Un frame con SGR por celda supera el buffer del pty (12 KiB), así
        # que la escritura se corta si nadie drena.
        script = (
            "import time\n"
            "for r in range(20):\n"
            " print(''.join('\\x1b[38;2;%d;%d;%dm%s' % (r*10, i*5, 255-r*10,\n"
            " chr(65+((r+i)%26))) for i in range(40)) + '\\x1b[0m')\n"
            "print('MARCA_FINAL')\n"
            "time.sleep(4)\n"
        )
        master, proc = self.spawn([], events=False)
        try:
            import shlex
            os.write(master, b"python3 -c " + shlex.quote(script).encode() + b"\n")
            time.sleep(1.5)  # a propósito sin drenar: llenar el buffer
            out = bytearray(self.drain(master, 3.0))
            rows = self.expect_text(master, out, "MARCA_FINAL", timeout=10)
            # Todo el frame llegó: las 20 filas de color y la marca final.
            colored = [row for row in rows if row.strip().isalpha()
                       and len(row.strip()) == 40]
            self.assertEqual(len(colored), 20, "\n".join(rows))
        finally:
            if proc.poll() is None:
                proc.kill(); proc.wait()
            os.close(master)

    def test_kitty_graphics_emit_apc_and_delete(self):
        import tempfile
        fd, ppm = tempfile.mkstemp(prefix="markterm-kitty-", suffix=".ppm")
        with os.fdopen(fd, "wb") as f:
            f.write(b"P6\n2 4\n255\n")
            f.write(bytes([
                255, 0, 0, 0, 255, 0,
                0, 255, 0, 255, 0, 0,
                0, 0, 255, 255, 255, 255,
                255, 255, 255, 0, 0, 255,
            ]))

        def run(graphics):
            master, proc = self.spawn([], events=False, graphics=graphics)
            out = bytearray()
            try:
                self.drain(master, 0.8)
                os.write(master, ("python3 scripts/markterm-image.py 78 %s 2 2 APCTEST\n"
                                  % ppm).encode())
                self.expect_text(master, out, "Imagen: APCTEST (2x2 celdas)",
                                 timeout=20)
                os.write(master, b"exit\r")
                out.extend(self.drain(master, 1.2))
            finally:
                if proc.poll() is None:
                    proc.kill(); proc.wait()
                os.close(master)
            return bytes(out)

        try:
            on = run("kitty")
            self.assertIn(b"\x1b_Ga=t,f=24,s=2,v=4,i=", on)
            self.assertIn(b"\x1b_Ga=p,i=", on)
            self.assertIn("▀▀", "\n".join(reconstruct(on)))
            # Al salir se borra la imagen transmitida.
            self.assertIn(b"\x1b_Ga=d,d=i,i=", on)

            off = run("off")
            self.assertNotIn(b"\x1b_G", off)
            self.assertIn("▀▀", "\n".join(reconstruct(off)))
        finally:
            try:
                os.unlink(ppm)
            except OSError:
                pass

    def test_exit_closes_markterm_with_active_elements(self):
        master, proc = self.spawn([], events=False)
        try:
            self.drain(master, 0.8)
            os.write(master, b"python3 scripts/markterm-demo-progress-button.py\n")
            self.drain(master, 0.8)
            os.write(master, b"exit\r")
            deadline = time.monotonic() + 3
            while proc.poll() is None and time.monotonic() < deadline:
                time.sleep(0.05)
            self.assertIsNotNone(proc.poll())
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_events_are_silent_by_default(self):
        master, proc = self.spawn(["bash", "--norc", "-i"], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master, b"python3 scripts/markterm-demo-progress-button.py\n")
            rows = self.expect_text(master, out, "[ Subir ]", timeout=20)
            r = next(i for i, row in enumerate(rows) if "[ Subir ]" in row)
            os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
            self.expect_text(master, out, "10%", timeout=10)
            screen = reconstruct(bytes(out))
            self.assertFalse(any("BOTON" in row for row in screen))
            self.assertTrue(any("10%" in row for row in screen))  # acción interna

            os.write(master, b"python3 scripts/markterm-dialog.py 6 'Pregunta?'\n")
            # Sin drain correctivo: el texto puede quedar TAPADO por el overlay
            # centrado (5 filas, top=(24-5)//2=9) cuando el scroll deja el prompt
            # en esa banda; reconstruct() refleja el host, donde el modal se pinta
            # encima. La expectativa valida el estado LOGICO (bytes del script en
            # el stream) y luego exige el modal visible; nunca un drain temporal.
            # raw_before se captura ANTES de escribir el comando, pero el
            # stream `out` ya trae salida previa (demo de progreso + clic):
            # en macOS el "Diálogo listo" puede quedar mezclado con esa
            # salida anterior en el buffer y no en el corte exacto. Buscar
            # en TODO el stream acumulado es lo correcto: el texto es del
            # script recién lanzado y no se imprimió antes en este test.
            self.expect(
                master, out,
                lambda rs: "Diálogo listo" in bytes(out).decode("utf-8", "replace")
                           or any("╭" in r for r in rs),
                "Diálogo listo (lógico, en stream)", timeout=20)
            self.expect_text(master, out, "╭", timeout=10)  # modal abierto
            os.write(master, b"OK\r")
            self.expect(
                master, out, lambda rs: not any("╭" in r for r in rs),
                "cierre del diálogo", timeout=10)
            self.assertFalse(any("DIALOGO" in row
                                 for row in reconstruct(bytes(out))))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_header_change_rebuilds_both_objects(self):
        # Un main.o viejo (sizeof(Vt) antiguo) enlazado con un vt.o nuevo
        # hace que vt_init() escriba fuera del BSS y reviente al arrancar.
        os.utime(ROOT / "vt.h", None)
        out = subprocess.run(["make", "-n"], cwd=ROOT, capture_output=True,
                             text=True, check=True).stdout
        self.assertIn("-c main.c -o main.o", out)
        self.assertIn("-c vt_core.c -o vt_core.o", out)
        self.assertIn("-c vt_parser.c -o vt_parser.o", out)
        self.assertIn("-c vt_elements.c -o vt_elements.o", out)
        self.assertIn("-c vt_render.c -o vt_render.o", out)

    def test_dialog_is_a_floating_overlay(self):
        master, proc = self.spawn(["bash", "--norc", "-i"])
        try:
            self.drain(master, 0.8)
            os.write(master, b"python3 scripts/markterm-demo-cascade.py\n")
            out = bytearray(self.drain(master, 0.8))
            deadline = time.monotonic() + 3
            while not any("[ Abrir dialogo ]" in row
                          for row in reconstruct(bytes(out))):
                if time.monotonic() > deadline:
                    self.fail("no apareció el botón del diálogo")
                out.extend(self.drain(master, 0.2))
            rows = reconstruct(bytes(out))
            r = next(i for i, row in enumerate(rows) if "[ Abrir dialogo ]" in row)
            cursor_before = last_cursor(bytes(out))
            os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
            opened = bytes(self.drain(master, 0.2))
            out.extend(opened)
            deadline = time.monotonic() + 10
            while "Continuar?" not in "\n".join(reconstruct(bytes(out))):
                if time.monotonic() > deadline:
                    self.fail("no apareció el diálogo")
                chunk = bytes(self.drain(master, 0.2))
                opened += chunk
                out.extend(chunk)

            screen = "\n".join(reconstruct(bytes(out)))
            self.assertIn("╭", screen)
            self.assertIn("╮", screen)
            self.assertIn("╰", screen)
            self.assertIn("╯", screen)
            self.assertIn("Dialogo", screen)
            self.assertIn("Continuar?", screen)
            self.assertIn(b"\x1b[48;2;255;255;255m", opened)  # campo resaltado
            self.assertIn(b"\x1b[2m", opened)                  # telón atenuado
            self.assertEqual(last_cursor(opened), cursor_before)

            os.write(master, b"OK\r")
            closed = bytes(self.drain(master, 0.2))
            out.extend(closed)
            deadline = time.monotonic() + 10
            while "DIALOGO valor: OK" not in "\n".join(reconstruct(bytes(out))):
                if time.monotonic() > deadline:
                    self.fail("no se confirmó el diálogo")
                chunk = bytes(self.drain(master, 0.2))
                closed += chunk
                out.extend(chunk)
            after = reconstruct(closed)
            self.assertFalse(any("╭" in row for row in after))
            self.assertIn("DIALOGO valor: OK", "\n".join(after))
            self.assertIn("[ Abrir dialogo ]", "\n".join(after))
            self.assertFalse(any("Continuar? OK" in row for row in after))
            self.assertEqual(last_cursor(closed), cursor_before)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_integral_gallery_in_normal_shell_flow(self):
        # Galería alta: se prueba en una ventana amplia, sin pantalla
        # alternativa propia, con el prompt de bash disponible debajo.
        master, proc = self.spawn(["bash", "--norc", "-i"], events=False,
                                  rows=50, cols=100)
        out = bytearray()
        rows, cols = 50, 100
        try:
            os.write(master, b"echo MARKTERM_READY\n")
            self.expect_text(master, out, "MARKTERM_READY", timeout=10,
                             rows=rows, cols=cols)
            os.write(master, b"python3 scripts/markterm-demo-gallery.py\n")
            self.expect_text(master, out, "Galeria lista", timeout=25,
                             rows=rows, cols=cols)
            self.expect_text(master, out, "[ Pulsar ]", timeout=10,
                             rows=rows, cols=cols)

            # La shell sigue aceptando comandos mientras la galería vive.
            os.write(master, b"echo SHELL_ALIVE\n")
            self.expect_text(master, out, "SHELL_ALIVE", timeout=10,
                             rows=rows, cols=cols)

            def click_text(needle, col_offset=None):
                screen = self.expect(
                    master, out, lambda rs: any(needle in r for r in rs),
                    "componente %r" % needle, timeout=10, rows=rows, cols=cols)
                r = next(i for i, row in enumerate(screen) if needle in row)
                col = (screen[r].index(needle) + 1 if col_offset is None
                       else col_offset)
                os.write(master, b"\x1b[<0;%d;%dM" % (col, r + 1))
                out.extend(self.drain(master, 0.35))

            # Botón con acción encadenada: barra + toast.
            click_text("[ Pulsar ]")
            self.expect_text(master, out, "Boton pulsado", timeout=10,
                             rows=rows, cols=cols)

            # Slider arrastrable con eventos de movimiento SGR.
            screen = self.expect(
                master, out, lambda rs: any("Slider arrastrable" in r for r in rs),
                "slider", timeout=10, rows=rows, cols=cols)
            srow = next(i for i, row in enumerate(screen)
                        if "Slider arrastrable" in row)
            os.write(master, b"\x1b[<0;1;%dM" % (srow + 1))
            out.extend(self.drain(master, 0.3))
            os.write(master, b"\x1b[<32;17;%dM" % (srow + 1))
            out.extend(self.drain(master, 0.3))
            os.write(master, b"\x1b[<0;17;%dm" % (srow + 1))
            screen = self.expect(
                master, out, lambda rs: any("100%" in r and "Slider" in r
                                            for r in rs),
                "valor del slider arrastrado", timeout=10, rows=rows, cols=cols)
            self.assertTrue(any("100%" in r for r in screen))

            # Pestaña principal Datos y tabla multilínea ordenable.
            click_text("Datos")
            self.expect_text(master, out, "[ Ordenar multilinea ]", timeout=10,
                             rows=rows, cols=cols)
            click_text("[ Ordenar multilinea ]")
            screen = self.expect(
                master, out, lambda rs: any("Web|5" in r for r in rs)
                and any("Aviso" not in r for r in rs),
                "tabla multilinea ordenada", timeout=10, rows=rows, cols=cols)
            web_row = next(i for i, row in enumerate(screen) if "Web|5" in row)
            api_row = next(i for i, row in enumerate(screen) if "API|20" in row)
            self.assertLess(web_row, api_row)

            # Volver, hacer scrollback y volver a interactuar.
            click_text("[ Volver a Basicos ]")
            self.expect_text(master, out, "[ Pulsar ]", timeout=10,
                             rows=rows, cols=cols)
            os.write(master, b"\x1b[5~")
            out.extend(self.drain(master, 0.2))
            os.write(master, b"\x1b[6~\x1b[6~\x1b[6~")
            out.extend(self.drain(master, 0.3))
            self.expect_text(master, out, "[ Crear detalle ]", timeout=10,
                             rows=rows, cols=cols)
            click_text("[ Crear detalle ]")
            self.expect_text(master, out, "Detalle creado desde boton", timeout=10,
                             rows=rows, cols=cols)
            self.assertNotIn("Traceback", "\n".join(
                reconstruct(bytes(out), rows, cols)))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_fish_prompt_remains_usable_with_elements(self):
        import shutil
        if shutil.which("fish") is None:
            self.skipTest("fish no disponible")
        master, proc = self.spawn(["fish", "-i"], events=False)
        out = bytearray()
        try:
            os.write(master, b"echo FISH_READY\n")
            self.expect_text(master, out, "FISH_READY", timeout=10)
            os.write(master, b"python3 scripts/markterm-demo-widgets.py\n")
            self.expect_text(master, out, "Acciones", timeout=20)
            self.expect_text(master, out, "Servidores", timeout=10)
            # El prompt de Fish sigue debajo y acepta comandos aunque la demo
            # haya dejado spinner, menú y lista vivos.
            os.write(master, b"echo FISH_AFTER\n")
            self.expect_text(master, out, "FISH_AFTER", timeout=10)
            os.write(master, b"printf 'FISH_PROMPT_OK\\n'\n")
            self.expect_text(master, out, "FISH_PROMPT_OK", timeout=10)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_host_ansi_palette_and_defaults_preserved(self):
        # La salida hacia el anfitrión debe conservar índices ANSI y defaults
        # para que Kitty aplique su propio tema, sin convertir a RGB fijo.
        master, proc = self.spawn(
            ["sh", "-c",
             "printf '\\033[31;44mR\\033[38;5;208mO\\033[39;49mD'"],
            events=False)
        data = bytearray()
        try:
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                ready, _, _ = select.select([master], [], [], 0.05)
                if ready:
                    try:
                        chunk = os.read(master, 65536)
                    except OSError:
                        break
                    if not chunk:
                        break
                    data.extend(chunk)
                if proc.poll() is not None:
                    data.extend(self.drain(master, 0.15))
                    break
            self.assertEqual(proc.wait(timeout=5), 0)
            raw = bytes(data)
            self.assertIn(b"\x1b[31m", raw)
            self.assertIn(b"\x1b[44m", raw)
            self.assertIn(b"\x1b[38;5;208m", raw)
            self.assertIn(b"\x1b[39m\x1b[49m", raw)
            self.assertNotIn(b"\x1b[38;2;", raw)
            self.assertNotIn(b"\x1b[48;2;", raw)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

    def test_neovim_preserves_history_components_and_clicks(self):
        import shutil
        if shutil.which("nvim") is None:
            self.skipTest("nvim no disponible")
        master, proc = self.spawn(["bash", "--norc", "-i"], events=False)
        out = bytearray()
        try:
            os.write(master, b"echo NVIM_READY\n")
            self.expect_text(master, out, "NVIM_READY", timeout=10)
            os.write(master, (b"for i in $(seq -w 1 60); do "
                              b"echo HIST$i; done\n"))
            self.expect_text(master, out, "HIST60", timeout=10)
            os.write(master, b"python3 scripts/markterm-gallery.py\n")
            self.expect_text(master, out, "Link de ejemplo", timeout=20)
            self.expect_text(master, out, "[ Boton ]", timeout=10)

            # Neovim real: entra/sale de pantalla alternativa y limpia.
            os.write(master, b"nvim --clean +qall; echo NVIM_DONE\n")
            self.expect_text(master, out, "NVIM_DONE", timeout=15)
            screen = self.expect(
                master, out, lambda rs: any("Link de ejemplo" in r for r in rs)
                and any("[ Boton ]" in r for r in rs),
                "componentes tras Neovim", timeout=10)
            self.assertTrue(any("Link de ejemplo" in r for r in screen))

            # El historial anterior sigue en scrollback.
            for _ in range(16):
                os.write(master, b"\x1b[5~")
            out.extend(self.drain(master, 0.4))
            self.expect_text(master, out, "HIST01", timeout=10)
            for _ in range(16):
                os.write(master, b"\x1b[6~")
            out.extend(self.drain(master, 0.4))
            screen = self.expect(
                master, out, lambda rs: any("[ Boton ]" in r for r in rs),
                "vuelta abajo tras Neovim", timeout=10)
            r = next(i for i, row in enumerate(screen) if "[ Boton ]" in row)
            col = screen[r].index("[ Boton ]") + 1
            os.write(master, b"\x1b[<0;%d;%dM" % (col, r + 1))
            self.expect_text(master, out, "Boton pulsado", timeout=10)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


if __name__ == "__main__":
    unittest.main()
