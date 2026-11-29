"""End-to-end smoke test: the private OSC <mark> sequence reaches the renderer."""

import os
import pathlib
import re
import pty
import select
import subprocess
import time
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
BIN = ROOT / "markterm"


class MarkTermTest(unittest.TestCase):
    def test_mark_sequence_is_rendered(self):
        master, slave = pty.openpty()
        proc = subprocess.Popen(
            [str(BIN), "sh", "-c", 'printf "\\033]9901;MARK\\007"; sleep 0.3'],
            stdin=slave, stdout=slave, stderr=slave, start_new_session=True,
        )
        os.close(slave)
        output = bytearray()
        try:
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                ready, _, _ = select.select([master], [], [], 0.1)
                if ready:
                    try:
                        output.extend(os.read(master, 65536))
                    except OSError:
                        break
                if proc.poll() is not None:
                    break
            self.assertEqual(proc.wait(timeout=5), 0)
            self.assertIn(b"MARK", bytes(output))
            self.assertIn(b"\x1b[s", bytes(output))
            self.assertIn(b"\x1b[?1049l\x1b[0m\x1b[u\x1b[?25h", bytes(output))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_demo_shows_mark_and_separator(self):
        master, slave = pty.openpty()
        proc = subprocess.Popen(
            [str(BIN), "--demo", "sh", "-c", "sleep 0.3"],
            stdin=slave, stdout=slave, stderr=slave, start_new_session=True,
        )
        os.close(slave)
        output = bytearray()
        try:
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                ready, _, _ = select.select([master], [], [], 0.1)
                if ready:
                    try:
                        output.extend(os.read(master, 65536))
                    except OSError:
                        break
                if proc.poll() is not None:
                    break
            self.assertEqual(proc.wait(timeout=5), 0)
            self.assertIn(b"MARKTERM", bytes(output))
            self.assertIn(b"\x1b[48;2;255;255;255m", bytes(output))
            self.assertIn(b"\x1b[?1006h", bytes(output))
            self.assertIn(b"\x1b[?1006l", bytes(output))
            positions = re.findall(rb"\x1b\[(\d+);(\d+)H", bytes(output))
            self.assertTrue(positions)
            self.assertGreaterEqual(int(positions[-1][0]), 3)  # shell row, not mark row
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_pageup_with_modifier_scrolls_and_is_not_forwarded(self):
        master, slave = pty.openpty()
        proc = subprocess.Popen(
            [str(BIN), "sh", "-c", "cat"],
            stdin=slave, stdout=slave, stderr=slave, start_new_session=True,
        )
        os.close(slave)

        def drain(seconds):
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

        try:
            drain(0.3)
            for i in range(30):
                os.write(master, ("line%02d\n" % i).encode())
            before = drain(0.4)
            os.write(master, b"\x1b[5;2~")  # Shift+PageUp
            after = drain(0.4)

            # Not echoed by the child as ^[[5;2~ (which was the bug).
            self.assertNotIn(b"^[[5;2~", before + after)
            # A scrollback view change forces a screen redraw.
            self.assertGreater(after.count(b"\x1b[2J"), before.count(b"\x1b[2J"))
        finally:
            proc.kill()
            proc.wait()
            os.close(master)


    def test_mouse_wheel_scrolls_back(self):
        master, slave = pty.openpty()
        proc = subprocess.Popen(
            [str(BIN), "sh", "-c", "cat"],
            stdin=slave, stdout=slave, stderr=slave, start_new_session=True,
        )
        os.close(slave)

        def drain(seconds):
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

        try:
            drain(0.3)
            for i in range(30):
                os.write(master, ("line%02d\n" % i).encode())
            before = drain(0.4)
            os.write(master, b"\x1b[<64;1;1M")  # SGR wheel up
            after = drain(0.4)
            self.assertGreater(after.count(b"\x1b[2J"), before.count(b"\x1b[2J"))
        finally:
            proc.kill()
            proc.wait()
            os.close(master)


    def test_mark_reappears_when_scrolling_back(self):
        master, slave = pty.openpty()
        command = (
            'printf "\\033]9901;HL\\007"; '
            'for i in $(seq 1 30); do echo LINE$i; done; sleep 2'
        )
        proc = subprocess.Popen(
            [str(BIN), "sh", "-c", command],
            stdin=slave, stdout=slave, stderr=slave, start_new_session=True,
        )
        os.close(slave)

        def drain(seconds):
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

        try:
            drain(0.5)
            os.write(master, b"\x1b[5~")
            drain(0.25)
            os.write(master, b"\x1b[5~")
            after = drain(0.3)
            self.assertIn(b"HL", after)
            self.assertIn(b"LINE", after)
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
        output = bytearray()
        try:
            deadline = time.monotonic() + 3
            while time.monotonic() < deadline:
                ready, _, _ = select.select([master], [], [], 0.05)
                if ready:
                    try:
                        output.extend(os.read(master, 65536))
                    except OSError:
                        break
                if proc.poll() is not None:
                    break
            self.assertEqual(proc.wait(timeout=3), 0)
            self.assertIn(b"OK", bytes(output))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            os.close(master)


    def test_scroll_fills_entire_screen(self):
        master, slave = pty.openpty()
        proc = subprocess.Popen(
            [str(BIN), "sh", "-c",
             "for i in $(seq 1 100); do echo LINE$i; done; sleep 2"],
            stdin=slave, stdout=slave, stderr=slave, start_new_session=True,
        )
        os.close(slave)

        def drain(seconds):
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

        try:
            drain(0.8)
            os.write(master, b"\x1b[5~")
            after = drain(0.3)
            visible = set(re.findall(rb"LINE\d+", after))
            self.assertGreaterEqual(len(visible), 20)
        finally:
            proc.kill()
            proc.wait()
            os.close(master)


if __name__ == "__main__":
    unittest.main()
