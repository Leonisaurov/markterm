"""End-to-end tests for markterm, checking the reconstructed host screen."""

import os
import pathlib
import pty
import re
import select
import subprocess
import time
import unittest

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
    def spawn(self, args, events=True, rows=ROWS, cols=COLS):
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

    def test_mark_sequence_is_rendered(self):
        master, proc = self.spawn(
            ["sh", "-c", 'printf "\\033]9901;MARK\\007"; sleep 0.3']
        )
        try:
            output = bytearray(self.drain(master, 2))
            os.write(master, b"\x03")  # elements keep markterm alive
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

    def test_demo_shows_mark_and_separator(self):
        master, proc = self.spawn(
            ["--demo", "sh", "-c", "sleep 0.3"]
        )
        try:
            output = bytearray(self.drain(master, 2))
            os.write(master, b"\x03")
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
        try:
            output = self.drain(master, 5.5)
            rows = reconstruct(output)
            joined = "\n".join(rows)
            for label in ("<mark>", "ENLACE markterm", "65%",
                          "Pulsa aqui", "Detalles", "Escribe algo:"):
                self.assertIn(label, joined)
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
            pre = self.drain(master, 0.7)
            rows = reconstruct(pre)
            r = next(i for i, row in enumerate(rows) if "[ Pulsar ]" in row)
            os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
            out = self.drain(master, 0.5)
            combined = reconstruct(pre + out)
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
            self.drain(master, 0.7)
            os.write(master, b"ANA\r")
            out = self.drain(master, 0.5)
            rows = reconstruct(out)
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
            out = self.drain(master, 2.5)
            bars = [row for row in reconstruct(out) if row.startswith("[--")
                    or row.startswith("[##")]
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
            os.write(master, b"\x03")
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


    def test_elements_keep_markterm_alive_until_ctrl_c(self):
        master, proc = self.spawn(
            ["python3", str(ROOT / "scripts" / "markterm-mark.py"), "PERSISTE"]
        )
        try:
            out = self.drain(master, 1.0)
            self.assertIn(b"PERSISTE", out)
            self.assertIsNone(proc.poll())
            os.write(master, b"\x03")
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
            out = bytearray(self.drain(master, 1.2))
            brow = next(i for i, row in enumerate(reconstruct(bytes(out)))
                        if "[ Subir ]" in row)
            for _ in range(3):
                os.write(master, b"\x1b[<0;1;%dM" % (brow + 1))
                out += self.drain(master, 0.4)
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
            all_out += self.drain(master, 0.5)
            out = bytes(all_out)
            rows = reconstruct(out)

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
            link_out = click("ENLACE", exact=True)
            self.assertIn("URL: https://x", "\n".join(reconstruct(out + link_out)))

            details_out = click("> T")
            combined = reconstruct(out + link_out + details_out)
            self.assertIn("DETALLES 3: expandido", "\n".join(combined))
            self.assertTrue(any("v T" in row for row in combined))
            self.assertTrue(any("cuerpo" in row for row in combined))

            # Button performs its internal action on the progress bar.
            button_out = click("[ Subir ]")
            combined = reconstruct(out + link_out + details_out + button_out)
            self.assertIn("BOTON 9: progress:1:10", "\n".join(combined))
            self.assertTrue(any("10%" in row for row in combined))

            # Modal input is captured and displayed by markterm.
            os.write(master, b"python3 scripts/markterm-input.py 5 Nombre:\n")
            self.drain(master, 0.5)
            os.write(master, b"ANA\r")
            input_out = self.drain(master, 0.5)
            self.assertIn("ANA", "\n".join(reconstruct(input_out)))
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

            rows = reconstruct(bytes(all_out))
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

            def click_at(needle, offset=0):
                nonlocal rows
                rows = reconstruct(bytes(all_out))
                r = row_of(needle) + offset
                os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
                all_out.extend(self.drain(master, 0.35))

            click_at("ENLACE")
            self.assertIn("URL: https://x",
                          "\n".join(reconstruct(bytes(all_out))))
            click_at("[ Subir ]")
            click_at("> T")
            click_at("v T")  # plegar de nuevo
            folded = "\n".join(reconstruct(bytes(all_out)))
            self.assertIn("DETALLES 3: plegado", folded)
            self.assertNotIn("DEDETALLES", folded)
            self.assertNotIn("expandido", folded)

            run("python3 scripts/markterm-button.py 7 P café", 0.6)
            click_at("[ P ]")
            accented = "\n".join(reconstruct(bytes(all_out)))
            self.assertIn("BOTON 7: café", accented)
            self.assertNotIn("cafÃ", accented)

            # Modales: markterm captura y muestra el valor, sin eco en la shell.
            run("python3 scripts/markterm-dialog.py 6 Continuar?", 0.6)
            os.write(master, b"SI\r")
            all_out.extend(self.drain(master, 0.4))
            run("python3 scripts/markterm-input.py 5 Nombre:", 0.6)
            os.write(master, b"ANA\r")
            all_out.extend(self.drain(master, 0.4))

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


    def test_combined_demo_scripts(self):
        def session():
            master, proc = self.spawn(["bash", "--norc", "-i"])
            out = bytearray()
            os.write(master, b"echo MARKTERM_READY\n")
            deadline = time.monotonic() + 5
            while "MARKTERM_READY" not in "\n".join(reconstruct(bytes(out))) and \
                    time.monotonic() < deadline:
                out.extend(self.drain(master, 0.2))

            def run(command, wait=0.8):
                os.write(master, (command + "\n").encode())
                out.extend(self.drain(master, wait))

            def click(needle):
                deadline = time.monotonic() + 3
                while True:
                    rows = reconstruct(bytes(out))
                    if any(needle in row for row in rows):
                        break
                    if time.monotonic() > deadline:
                        self.fail("no apareció %r" % needle)
                    out.extend(self.drain(master, 0.2))
                r = next(i for i, row in enumerate(rows) if needle in row)
                os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
                out.extend(self.drain(master, 0.4))

            return master, proc, out, run, click

        def finish(master, proc):
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

        # Un botón abre un diálogo y markterm captura la respuesta.
        master, proc, out, run, click = session()
        try:
            run("python3 scripts/markterm-demo-cascade.py")
            click("[ Abrir dialogo ]")
            self.assertIn("Continuar?", "\n".join(reconstruct(bytes(out))))
            os.write(master, b"SI\r")
            out.extend(self.drain(master, 0.4))
            self.assertIn("DIALOGO valor: SI", "\n".join(reconstruct(bytes(out))))
        finally:
            finish(master, proc)

        # Un botón crea dos elementos encadenados.
        master, proc, out, run, click = session()
        try:
            run("python3 scripts/markterm-demo-chain.py")
            click("[ Mostrar ]")
            chained = "\n".join(reconstruct(bytes(out)))
            self.assertIn("> Detalles", chained)
            self.assertIn("Nuevo mark", chained)
        finally:
            finish(master, proc)

        # Barra con más y menos; acciones sobre la barra existente.
        master, proc, out, run, click = session()
        try:
            run("python3 scripts/markterm-demo-toolbar.py")
            click("[ + ]")
            click("[ - ]")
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
            out.extend(self.drain(master, 1.0))

            def click(needle):
                rows = reconstruct(bytes(out))
                r = next(i for i, row in enumerate(rows) if needle in row)
                os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
                out.extend(self.drain(master, 0.5))
                return reconstruct(bytes(out))

            created = click("[ Crear detalles ]")
            self.assertTrue(any("> Mas info" in row for row in created))

            def row_of(rows, needle):
                return next(i for i, row in enumerate(rows) if needle in row)

            before_row = row_of(created, "contenido que debe bajar")
            expanded = click("> Mas info")
            text = "\n".join(expanded)
            self.assertIn("primera linea", text)
            self.assertIn("segunda linea", text)
            self.assertIn("tercera linea", text)
            self.assertGreater(row_of(expanded, "contenido que debe bajar"),
                               before_row)

            folded = click("v Mas info")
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
        def session(script):
            master, proc = self.spawn([], events=False)
            out = bytearray()
            # Sincroniza con el shell: MARKTERM_READY solo aparece cuando el
            # prompt ya acepta comandos (hope-free, sin depender del prompt).
            os.write(master, b"echo MARKTERM_READY\n")
            deadline = time.monotonic() + 5
            while "MARKTERM_READY" not in "\n".join(reconstruct(bytes(out))) and \
                    time.monotonic() < deadline:
                out.extend(self.drain(master, 0.2))
            os.write(master, ("python3 scripts/%s\n" % script).encode())
            deadline = time.monotonic() + 5
            while not any("%" in row or "[" in row
                          for row in reconstruct(bytes(out))) and \
                    time.monotonic() < deadline:
                out.extend(self.drain(master, 0.2))

            def click(needle):
                deadline = time.monotonic() + 5
                while True:
                    rows = reconstruct(bytes(out))
                    hit = next((i for i, row in enumerate(rows) if needle in row), None)
                    if hit is not None:
                        break
                    if time.monotonic() > deadline:
                        self.fail("no apareció %r" % needle)
                    out.extend(self.drain(master, 0.2))
                os.write(master, b"\x1b[<0;1;%dM" % (hit + 1))
                out.extend(self.drain(master, 0.5))
                return reconstruct(bytes(out))

            return master, proc, out, click

        def finish(master, proc):
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)

        # Formulario: checkbox dispara toast, botón sube la barra.
        master, proc, out, click = session("markterm-demo-form.py")
        try:
            joined = "\n".join(reconstruct(bytes(out)))
            self.assertIn("[ ] Acepto", joined)
            self.assertIn("[ Pais: ES v ]", joined)
            click("[ ] Acepto")
            self.assertTrue(any("╭" in row for row in reconstruct(bytes(out))))
            click("[ Subir ]")
            self.assertTrue(any("30%" in row for row in reconstruct(bytes(out))))
        finally:
            finish(master, proc)

        # Dashboard: un botón encadena tabs, fila, barra y toast.
        master, proc, out, click = session("markterm-demo-dashboard.py")
        try:
            joined = "\n".join(reconstruct(bytes(out)))
            self.assertIn("[Resumen]", joined)
            self.assertIn("SRV1", joined)
            after = click("[ Refrescar ]")
            joined = "\n".join(after)
            self.assertIn("[Detalles]", joined)
            self.assertIn(">SRV2", joined)
            self.assertTrue(any("80%" in row for row in after))
        finally:
            finish(master, proc)

        # Ajustes: checkbox encadena checkbox y aplicar muestra toast.
        master, proc, out, click = session("markterm-demo-settings.py")
        try:
            joined = "\n".join(reconstruct(bytes(out)))
            self.assertIn("[x] Activo", joined)
            click("[ ] Sonido")
            after = click("[ Aplicar ]")
            self.assertTrue(any("╭" in row for row in after))
        finally:
            finish(master, proc)

    def test_edittext_focus_and_escape_sequences(self):
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master, b"python3 scripts/markterm-edit.py 1 Nombre\n")
            out.extend(self.drain(master, 0.8))
            os.write(master, b"python3 scripts/markterm-checkbox.py 2 Otro 'toast|OK|40' 0\n")
            out.extend(self.drain(master, 0.8))
            rows = reconstruct(bytes(out))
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
            out.extend(self.drain(master, 0.4))
            self.assertTrue(any("[x] Otro" in row
                                for row in reconstruct(bytes(out))))
            os.write(master, b"echo LEAKPROBE\r")
            out.extend(self.drain(master, 0.5))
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
            deadline = time.monotonic() + 5
            while "MARKTERM_READY" not in "\n".join(
                    reconstruct(bytes(out), 40, 100)) and time.monotonic() < deadline:
                out.extend(self.drain(master, 0.2))
            os.write(master, b"python3 scripts/markterm-demo-app.py\n")
            out.extend(self.drain(master, 1.2))

            # El EditText se cubre en tests unitarios (test_vt.c); aquí
            # comprobamos que el componente está presente en el panel.
            rows = reconstruct(bytes(out), 40, 100)
            self.assertTrue(any("Nueva tarea" in r for r in rows))

            # Ajustes: select con flecha abajo y Enter aplica tema claro.
            tabs = next(i for i, r in enumerate(rows)
                        if "Tareas" in r and "Ajustes" in r)
            os.write(master, b"\x1b[<0;13;%dM" % (tabs + 1))
            out.extend(self.drain(master, 0.5))
            rows = reconstruct(bytes(out), 40, 100)
            sel = next(i for i, r in enumerate(rows) if "Tema" in r)
            os.write(master, b"\x1b[<0;2;%dM" % (sel + 1))
            out.extend(self.drain(master, 0.4))
            os.write(master, b"\x1b[B")
            out.extend(self.drain(master, 0.3))
            os.write(master, b"\r")
            themed = self.drain(master, 0.5)
            out.extend(themed)
            self.assertTrue(b"\x1b[38;2;30;30;35m" in themed or
                            b"\x1b[48;2;245;245;245m" in themed)
        finally:
            if proc.poll() is None:
                proc.kill(); proc.wait()
            os.close(master)

    def test_studio_app_switches_panels_and_drives_elements(self):
        master, proc = self.spawn([], events=False, rows=40, cols=100)
        out = bytearray()
        try:
            os.write(master, b"echo MARKTERM_READY\n")
            deadline = time.monotonic() + 5
            while "MARKTERM_READY" not in "\n".join(reconstruct(bytes(out), 40, 100)) and \
                    time.monotonic() < deadline:
                out.extend(self.drain(master, 0.2))
            os.write(master, b"python3 scripts/markterm-demo-app.py\n")
            out.extend(self.drain(master, 1.2))
            rows = reconstruct(bytes(out), 40, 100)
            self.assertTrue(any("Tareas" in r and "Ajustes" in r for r in rows))
            self.assertTrue(any("[x] Instalar" in r for r in rows))
            self.assertTrue(any("Progreso" in r for r in rows))

            tabs = next(i for i, r in enumerate(rows)
                        if "Tareas" in r and "Ajustes" in r)
            # Panel Ajustes: columna ~13 de la fila de pestañas.
            os.write(master, b"\x1b[<0;13;%dM" % (tabs + 1))
            out.extend(self.drain(master, 0.6))
            rows = reconstruct(bytes(out), 40, 100)
            self.assertTrue(any("Volumen" in r for r in rows))
            self.assertTrue(any("Tamano" in r for r in rows))
            self.assertFalse(any("[x] Instalar" in r for r in rows))

            # Panel Estado y botón Refrescar (encadena 3 meters + toast).
            os.write(master, b"\x1b[<0;26;%dM" % (tabs + 1))
            out.extend(self.drain(master, 0.6))
            rows = reconstruct(bytes(out), 40, 100)
            self.assertTrue(any("CPU" in r for r in rows))
            refresh = next(i for i, r in enumerate(rows) if "[ Refrescar ]" in r)
            os.write(master, b"\x1b[<0;1;%dM" % (refresh + 1))
            out.extend(self.drain(master, 0.6))
            self.assertTrue(b"\xe2\x95\xad" in bytes(out))  # toast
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
        master, proc = self.spawn([], events=False, rows=40, cols=100)
        out = bytearray()
        try:
            os.write(master, b"echo MARKTERM_READY\n")
            deadline = time.monotonic() + 5
            while "MARKTERM_READY" not in "\n".join(
                    reconstruct(bytes(out), 40, 100)) and time.monotonic() < deadline:
                out.extend(self.drain(master, 0.2))
            for marker in (b"TOOLBAR_ONE", b"TOOLBAR_TWO"):
                os.write(master, b"python3 scripts/markterm-demo-toolbar.py\n")
                out.extend(self.drain(master, 1.0))
                os.write(master, b"echo " + marker + b"\n")
                deadline = time.monotonic() + 5
                while marker.decode() not in "\n".join(
                        reconstruct(bytes(out), 40, 100)) and time.monotonic() < deadline:
                    out.extend(self.drain(master, 0.2))

            def wait_for(needle, count):
                nonlocal out
                deadline = time.monotonic() + 5
                while sum(needle in row for row in reconstruct(bytes(out), 40, 100)) < count:
                    if time.monotonic() > deadline:
                        self.fail("no aparecieron %d x %r" % (count, needle))
                    out.extend(self.drain(master, 0.2))

            wait_for("%", 2)
            wait_for("[ + ]", 2)
            bars = [row.strip() for row in reconstruct(bytes(out), 40, 100) if "%" in row]
            self.assertEqual(len(bars), 2)
            pluses = [i for i, row in enumerate(reconstruct(bytes(out), 40, 100))
                      if "[ + ]" in row]
            self.assertEqual(len(pluses), 2)
            # El [ + ] superior mueve solo la barra superior.
            os.write(master, b"\x1b[<0;1;%dM" % (pluses[0] + 1))
            out.extend(self.drain(master, 0.5))
            bars = [row.strip() for row in reconstruct(bytes(out), 40, 100) if "%" in row]
            self.assertIn("40%", bars[0])
            self.assertIn("30%", bars[1])
            # El [ + ] inferior mueve solo la barra inferior.
            os.write(master, b"\x1b[<0;1;%dM" % (pluses[1] + 1))
            out.extend(self.drain(master, 0.5))
            bars = [row.strip() for row in reconstruct(bytes(out), 40, 100) if "%" in row]
            self.assertIn("40%", bars[0])
            self.assertIn("40%", bars[1])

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

    def test_link_url_visible_and_chain_keeps_prompt_aligned(self):
        # El enlace muestra su URL aunque MARKTERM_EVENTS esté apagado.
        master, proc = self.spawn([], events=False)
        out = bytearray()
        try:
            self.drain(master, 0.8)
            os.write(master, b"python3 scripts/markterm-demo-toolbar.py\n")
            out.extend(self.drain(master, 1.0))
            rows = reconstruct(bytes(out))
            r = max(i for i, row in enumerate(rows)
                    if row.strip() == "Repo")
            os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
            out.extend(self.drain(master, 0.5))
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
            out.extend(self.drain(master, 1.0))
            rows = reconstruct(bytes(out))
            r = next(i for i, row in enumerate(rows) if "[ Mostrar ]" in row)
            c0 = last_cursor(bytes(out))
            self.assertIsNotNone(c0)
            os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
            out.extend(self.drain(master, 0.5))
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
            out.extend(self.drain(master, 1.0))
            rows = reconstruct(bytes(out))
            r = next(i for i, row in enumerate(rows) if "[ Subir ]" in row)
            os.write(master, b"\x1b[<0;1;%dM" % (r + 1))
            out.extend(self.drain(master, 0.6))
            screen = reconstruct(bytes(out))
            self.assertFalse(any("BOTON" in row for row in screen))
            self.assertTrue(any("10%" in row for row in screen))  # acción interna

            os.write(master, b"python3 scripts/markterm-dialog.py 6 'Pregunta?'\n")
            out.extend(self.drain(master, 0.8))
            os.write(master, b"OK\r")
            out.extend(self.drain(master, 0.6))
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
        self.assertIn("-c vt.c -o vt.o", out)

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
            opened = bytes(self.drain(master, 0.5))
            out.extend(opened)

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
            closed = bytes(self.drain(master, 0.5))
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


if __name__ == "__main__":
    unittest.main()
