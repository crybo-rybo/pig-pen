"""Drive the actual fullscreen loop in a Unix pseudoterminal and a local HTTP stub."""

from __future__ import annotations

import fcntl
import http.client
import json
import os
import pathlib
import pty
import resource
import select
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import termios
import time
import unittest

from headless_integration_tests import text_stream, tool_call_stream


class TerminalTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.logs = pathlib.Path(directory.name)
        self.server = socket.create_server(("127.0.0.1", 0))
        self.addCleanup(self.server.close)
        self.server.settimeout(5)
        self.command = [
            executable,
            "--model",
            "test-model",
            "--turns",
            "1",
            "--base-url",
            f"http://127.0.0.1:{self.server.getsockname()[1]}/v1",
            "--log-dir",
            str(self.logs),
        ]
        self.master, self.slave = pty.openpty()
        self.addCleanup(os.close, self.master)
        self.addCleanup(os.close, self.slave)
        fcntl.ioctl(self.slave, termios.TIOCSWINSZ, struct.pack("HHHH", 26, 100, 0, 0))

    def start(self, **options):
        self.process = subprocess.Popen(
            self.command,
            stdin=self.slave,
            stdout=self.slave,
            stderr=self.slave,
            **options,
        )
        self.addCleanup(self.process.wait, 5)
        self.addCleanup(self.process.kill)
        self.output = b""
        self.read_until(b"THINKING")

    def read_until(self, marker):
        deadline = time.monotonic() + 7
        while marker not in self.output:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([self.master], [], [], remaining)[0]:
                self.fail(f"missing {marker!r}, last output {self.output[-300:]!r}")
            self.output += os.read(self.master, 65536)
        end = self.output.index(marker) + len(marker)
        self.output = self.output[end:]

    def request(self):
        connection, _ = self.server.accept()
        self.addCleanup(connection.close)
        connection.settimeout(5)
        with connection.makefile("rb") as stream:
            self.assertIn(b"/v1/chat/completions", stream.readline())
            headers = http.client.parse_headers(stream)
            body = json.loads(stream.read(int(headers["Content-Length"])))
            self.assertEqual(body["model"], "test-model")
        return connection

    def respond(self, body):
        with self.request() as connection:
            connection.sendall(
                b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                + f"Content-Length: {len(body)}\r\nConnection: close\r\n\r\n".encode()
                + body
            )

    def check_exit(self, status, reason):
        self.read_until(b"summary finish_reason=" + reason.encode())
        self.read_until(b"log_path=")
        self.assertEqual(self.process.wait(timeout=5), status)
        (log,) = self.logs.glob("*.jsonl")
        footer = json.loads(log.read_text().splitlines()[-1])
        self.assertEqual(footer["type"], "footer")
        self.assertTrue(footer["complete"])
        self.assertEqual(footer["finish_reason"], reason)

    def test_redirected_input_or_output(self):
        for stdin, stdout in [
            (subprocess.DEVNULL, self.slave),
            (self.slave, subprocess.DEVNULL),
        ]:
            with self.subTest(stdin=stdin, stdout=stdout):
                result = subprocess.run(
                    self.command,
                    stdin=stdin,
                    stdout=stdout,
                    stderr=subprocess.PIPE,
                    timeout=3,
                    check=False,
                )
                self.assertEqual(result.returncode, 2)
                self.assertIn(b"pig-pen-headless", result.stderr)
                self.assertFalse(list(self.logs.iterdir()))

    @unittest.skipUnless(sys.version_info >= (3, 11), "requires Popen process_group")
    def test_termination_after_resume(self):
        # A separate, non-orphaned process group allows real job-control stops.
        self.start(process_group=0)
        self.request()
        os.write(self.master, b"\x1a")  # Ctrl+Z
        self.read_until(b"\x1b[?1049l")
        deadline = time.monotonic() + 5
        while True:
            pid, status = os.waitpid(self.process.pid, os.WUNTRACED | os.WNOHANG)
            if pid:
                self.assertTrue(os.WIFSTOPPED(status))
                break
            if time.monotonic() > deadline:
                self.fail("Ctrl+Z did not suspend the TUI")
            time.sleep(0.01)
        self.process.send_signal(signal.SIGCONT)
        self.read_until(b"\x1b[?1049h")
        self.process.send_signal(signal.SIGTERM)
        self.check_exit(143, "stopped")

    def test_sigint(self):
        self.start()
        self.request()
        self.process.send_signal(signal.SIGINT)
        self.check_exit(130, "stopped")

    def test_ctrl_c_is_an_intentional_quit(self):
        self.start()
        self.request()
        os.write(self.master, b"\x03")
        self.check_exit(0, "stopped")

    def test_provider_failure(self):
        self.start()
        with self.request() as connection:
            connection.sendall(b"HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n")
        self.read_until(b"Run finished (error)")
        os.write(self.master, b"q")
        self.check_exit(1, "error")

    @unittest.skipUnless(hasattr(resource, "prlimit"), "requires Linux prlimit")
    def test_metrics_failure(self):
        # Inherit Python's ignored SIGXFSZ so the logger gets a write error.
        self.start(restore_signals=False)
        (log,) = self.logs.glob("*.jsonl")
        size = log.stat().st_size
        resource.prlimit(self.process.pid, resource.RLIMIT_FSIZE, (size, size))
        self.respond(text_stream("done"))
        self.read_until(b"Metrics error")
        os.write(self.master, b"q")
        self.read_until(b"log_path=")
        self.assertEqual(self.process.wait(timeout=5), 4)

    def test_guidance_and_tools_stay_in_their_turn(self):
        self.command.extend(["--turns", "2"])
        fcntl.ioctl(self.slave, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 140, 0, 0))
        self.start()
        os.write(self.master, b"xyzglook north\r")
        self.read_until(b"queued guidance: 1")
        self.respond(text_stream("first response"))
        self.respond(tool_call_stream("scan", "look", {"direction": "north"}))
        self.respond(text_stream("second response"))
        self.read_until(b"Run finished")
        for label in [
            b"Turn 1",
            b"Zero decoded",
            b"first response",
            b"Turn 2",
            b"Guide: look north",
            b"look north -> clear",
            b"second response",
        ]:
            self.read_until(label)
        os.write(self.master, b"q")
        self.check_exit(0, "turn_budget")

    def test_scroll_within_one_reply_and_read_full_json(self):
        self.start()
        self.respond(tool_call_stream("scan", "look", {"direction": "north"}))
        self.respond(text_stream("\n".join(f"line{i:03}" for i in range(100))))
        self.read_until(b"line099")
        # The tail has room for 15 lines. Step through the middle of a single
        # multi-line message, then switch tabs and restore the scroll position.
        for number in range(75, 0, -10):
            os.write(self.master, b"\x1b[5~")
            self.read_until(f"line{number:03}".encode())
        os.write(self.master, b"2")
        self.read_until(b'wall_at_distance":5}')
        os.write(self.master, b"1")
        self.read_until(b"line005")
        os.write(self.master, b"G")
        self.read_until(b"line099")
        os.write(self.master, b"q")
        self.check_exit(0, "turn_budget")

    def test_restart_after_finish(self):
        self.start()
        self.respond(text_stream("first run done"))
        self.read_until(b"Run finished (turn_budget)")
        self.read_until(b"press r to restart or q to quit")
        self.read_until(b"[r] restart")
        (first_log,) = self.logs.glob("*.jsonl")

        os.write(self.master, b"r")
        self.respond(text_stream("second run done"))
        self.read_until(b"Run finished (turn_budget)")
        self.read_until(b"second run done")

        logs = sorted(self.logs.glob("*.jsonl"))
        self.assertEqual(len(logs), 2)
        self.assertIn(first_log, logs)
        second_log = next(log for log in logs if log != first_log)

        os.write(self.master, b"q")
        self.read_until(b"summary finish_reason=turn_budget")
        self.read_until(b"log_path=")
        self.read_until(second_log.name.encode())
        self.assertEqual(self.process.wait(timeout=5), 0)

        for log in logs:
            footer = json.loads(log.read_text().splitlines()[-1])
            self.assertEqual(footer["type"], "footer")
            self.assertTrue(footer["complete"])
            self.assertEqual(footer["finish_reason"], "turn_budget")


if __name__ == "__main__":
    executable = sys.argv.pop(1)
    unittest.main()
