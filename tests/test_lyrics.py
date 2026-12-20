# SPDX-License-Identifier: MPL-2.0
"""The desktop build as NBT Manager starts it: the health check without a
window, a user launch under Xvfb with the iDrive controller's socket (the
music page from the service's report); the signed package's declaration;
the notices being current."""

import os
from pathlib import Path
import re
import select
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
APP = Path(os.environ.get("NBT_LYRICS_APP", ROOT / "build/nbt-lyrics-host"))
MGR_DIR = Path(os.environ.get("NBT_MGR_DIR", ROOT.parent / "manager"))
SDK_DIR = Path(os.environ.get("NBT_SDK_DIR", ROOT.parent / "sdk"))
FORM = os.environ.get("NBT_APP_FORM", "native")  # the Makefile's FORM

PUSH, BACK = 1 << 0, 1 << 2  # the SDK's nbt/controller_wire.h


def png(width, height):
    """A small RGB PNG: a gradient."""
    import struct
    import zlib

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    rows = b"".join(b"\0" + bytes(c for x in range(width) for c in (x * 6, y * 8, 200)) for y in range(height))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def controller_state(sequence, keys=0, rotation=0):
    return struct.pack("<BBBBIIi", 0x43, 1, 1, 0, sequence, keys, rotation)


def xvfb():
    r, w = os.pipe()
    proc = subprocess.Popen(
        ["Xvfb", "-displayfd", str(w), "-screen", "0", "1280x480x24", "-nolisten", "tcp"],
        pass_fds=(w,), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    os.close(w)
    number = b""
    while not number.endswith(b"\n"):
        ready, _, _ = select.select([r], [], [], 10)
        chunk = os.read(r, 1) if ready else b""
        if not chunk:
            break
        number += chunk
    os.close(r)
    return proc, ":" + number.decode().strip()


class App:
    """The application, its log (standard error) read by line."""

    def __init__(self, env, args=(), pass_fds=()):
        full = {k: v for k, v in os.environ.items() if not k.startswith("NBT_")}
        full.update(env)
        self.proc = subprocess.Popen([str(APP), *args], stdout=subprocess.DEVNULL,
                                     stderr=subprocess.PIPE, env=full, pass_fds=pass_fds)
        self.lines, self.seen, self.buf = [], [], b""

    def wait(self, pattern, timeout=20.0):
        regex, deadline = re.compile(pattern), time.monotonic() + timeout
        while True:
            while b"\n" in self.buf:
                raw, self.buf = self.buf.split(b"\n", 1)
                line = raw.decode(errors="replace")
                self.lines.append(line)
                self.seen.append(line)
            for i, line in enumerate(self.lines):
                if regex.search(line):
                    del self.lines[: i + 1]
                    return line
            fd = self.proc.stderr.fileno()
            left = deadline - time.monotonic()
            ready, _, _ = select.select([fd], [], [], max(0.0, left)) if left > 0 else ([], [], [])
            chunk = os.read(fd, 4096) if ready else b""
            if not chunk:
                raise AssertionError(f"no line matching {pattern!r}; saw {self.seen[-30:]!r}")
            self.buf += chunk

    def stop(self, sig=signal.SIGTERM):
        """Sends `sig` (None: only waits for the end) and returns the status."""
        if sig is not None and self.proc.poll() is None:
            self.proc.send_signal(sig)
        _, err = self.proc.communicate(timeout=20)
        self.buf += err
        return self.proc.returncode


@unittest.skipUnless(os.access(APP, os.X_OK), f"{APP} not built")
class CheckLaunchTest(unittest.TestCase):
    def test_reports_ready_without_a_window(self):
        """As NBT Manager runs it after an install or an update: no display,
        ready on --ready-fd, heartbeats, then SIGTERM ends it with status 0."""
        with tempfile.TemporaryDirectory() as data:
            lease_fd = os.open(Path(data) / "lease", os.O_CREAT | os.O_RDWR, 0o600)
            rfd, wfd = os.pipe()
            env = {"NBT_LAUNCH": "check", "NBT_DATA_DIR": data}
            app = App(env, ["--ready-fd", str(wfd), "--lease-fd", str(lease_fd)], (wfd, lease_fd))
            os.close(wfd)
            try:
                app.wait(r"ready, 1280x480")
                for _ in range(2):  # ready, then a heartbeat
                    readable, _, _ = select.select([rfd], [], [], 5.0)
                    self.assertEqual(os.read(rfd, 1) if readable else b"", b"R")
                self.assertEqual(app.stop(), 0, app.seen[-20:])
            finally:
                if app.proc.poll() is None:
                    app.proc.kill()
                os.close(rfd)
                os.close(lease_fd)


@unittest.skipUnless(os.access(APP, os.X_OK), f"{APP} not built")
@unittest.skipUnless(shutil.which("Xvfb"), "Xvfb not installed")
class UserLaunchTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="nbt-lyrics-"))
        self.x, self.display = xvfb()
        self.controller_app, self.controller = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)

    def tearDown(self):
        self.controller_app.close()
        self.controller.close()
        self.x.terminate()
        self.x.wait(timeout=5)
        shutil.rmtree(self.tmp, ignore_errors=True)

    def start(self, caps="show,controller", assets=None, **settings):
        env = {
            "NBT_LAUNCH": "user", "DISPLAY": self.display, "LIBGL_ALWAYS_SOFTWARE": "1",
            "NBT_NO_AUDIO": "1", "NBT_DATA_DIR": str(self.tmp),
            "NBT_BRIDGE_CAPS": caps,
            "NBT_CONTROLLER_FD": str(self.controller_app.fileno()),
        }
        env.update({"NBT_SETTING_" + k.upper(): v for k, v in settings.items()})
        if assets:
            env["NBT_ASSETS_DIR"] = assets
        app = App(env, pass_fds=(self.controller_app.fileno(),))
        self.addCleanup(lambda: app.proc.poll() is None and app.proc.kill())
        app.wait(r"ready, 1280x480, caps " + caps)
        return app

    def test_it_runs_and_stops_when_asked(self):
        app = self.start(debug_log="on")
        time.sleep(0.5)
        self.assertIsNone(app.proc.poll())
        self.assertEqual(app.stop(), 0, app.seen[-20:])

    def test_the_music_page_shows_the_services_report(self):
        """With a service (caps service): the screen reads its report every
        moment, draws the lyrics with the package's font files and the
        song's artwork (a PNG here)."""
        cover = self.tmp / "cover.png"
        cover.write_bytes(png(40, 30))
        now_ms = int(time.monotonic() * 1000)
        report = (f"R\t{now_ms + 100000}\tshowing\tplane\t257\t10\t10\t0\t0\t0\t3\t1\t42\t7\t1\t1f:221x158\n"
                  "S\tpps /pps/iap2/nowplaying#MediaItemTitle\tauto\t第一句歌词\t第一句歌词\t\n"
                  f"M\t1\tPlaying\t1000\t{now_ms}\t200000\t164\t{cover.stat().st_size}\t1\t{cover}\t"
                  "我想，我想\t洪启\t一个人的旅行\t波点音乐\n"
                  "E\n")
        app = self.start(caps="show,controller,service", assets=str(ROOT / "assets"), debug_log="on")
        app.wait(r"fonts: \S+ regular \d+ bytes, bold \d+ bytes")
        app.wait(r"fonts: Noto Sans SC \(any character\)")
        # The report's stamp is the service's clock: write it as the screen's now.
        stop = time.monotonic() + 10
        while time.monotonic() < stop:
            stamp = int(time.monotonic() * 1000)
            (self.tmp / "report").write_text(report.replace(str(now_ms + 100000), str(stamp)))
            try:
                app.wait(r"report read: cluster showing, song yes", timeout=0.6)
                break
            except AssertionError:
                pass
        else:
            self.fail(app.seen[-20:])
        app.wait(r"artwork: " + re.escape(str(cover)) + r", 40x30, shown")
        # The next line, within a moment.
        stamp = int(time.monotonic() * 1000)
        (self.tmp / "report").write_text(report.replace(str(now_ms + 100000), str(stamp))
                                         .replace("第一句歌词\t第一句歌词\t", "第二句\t第二句\t第一句歌词"))
        app.wait(r"screen line: '第二句'", timeout=2)
        self.assertEqual(app.stop(), 0, app.seen[-20:])

    def test_without_a_report_or_assets_it_waits(self):
        app = self.start(caps="show,controller,service")
        app.wait(r"fonts: no assets folder, the built-in characters only")
        app.wait(r"fonts: built in \(common characters\)")
        time.sleep(0.5)
        self.assertEqual(app.stop(), 0, app.seen[-20:])

    def test_a_long_back_hold_quits(self):
        app = self.start()
        self.controller.send(controller_state(1))  # keys count once all were seen up
        self.controller.send(controller_state(2, BACK))
        app.wait(r"BACK: closing", timeout=3)
        self.assertEqual(app.stop(None), 0, app.seen[-20:])

    def test_back_tapped_quits(self):
        app = self.start()
        self.controller.send(controller_state(1))
        self.controller.send(controller_state(2, BACK))
        time.sleep(0.1)
        self.controller.send(controller_state(3))
        app.wait(r"BACK: closing", timeout=3)
        self.assertEqual(app.stop(None), 0, app.seen[-20:])

    def test_the_buttons_go_to_the_service(self):
        """A push presses the focused button (play/pause); the knob moves the
        focus; the press goes to the service in a file."""
        app = self.start(caps="show,controller,service")
        self.controller.send(controller_state(1))
        self.controller.send(controller_state(2, PUSH))
        self.controller.send(controller_state(3))
        def command(kind):  # logged, then written
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                path = self.tmp / "command"
                if path.exists() and path.read_text().endswith(f" {kind}\n"):
                    return path.read_text().split()
                time.sleep(0.05)
            self.fail(f"no {kind} written: {app.seen[-10:]}")

        app.wait(r"button: play", timeout=8)
        stamp, kind = command("play")
        self.assertEqual(kind, "play")
        self.assertLess(abs(int(stamp) - time.monotonic() * 1000), 5000)
        self.controller.send(controller_state(4, 0, 1))  # the knob to the right: next
        time.sleep(0.2)
        self.controller.send(controller_state(5, PUSH, 1))
        self.controller.send(controller_state(6, 0, 1))
        app.wait(r"button: next", timeout=8)
        command("next")
        self.assertEqual(app.stop(), 0, app.seen[-20:])

    def test_the_language_setting_wins(self):
        app = self.start(language="zh")
        app.wait(r"language: zh \(the setting\)")
        self.assertEqual(app.stop(), 0, app.seen[-20:])


class PackageTest(unittest.TestCase):
    def test_the_package_declares_its_bridge_and_settings(self):
        """The Makefile's FORM, signed with a throw-away key: with the runner
        (module, guest) `runner`; native, without."""
        verify = MGR_DIR / "build" / "nbt-verify"
        if not (MGR_DIR / "tools/package.py").exists() or not verify.exists():
            self.skipTest("the manager's tools/package.py or build/nbt-verify is missing")
        if not shutil.which("openssl"):
            self.skipTest("openssl is missing")
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            key, public = tmp / "app.key", tmp / "app.pub"
            subprocess.run(["openssl", "genrsa", "-out", key, "3072"], check=True, capture_output=True)
            subprocess.run(["openssl", "rsa", "-in", key, "-pubout", "-out", public], check=True,
                           capture_output=True)
            # A stand-in for the payload: an ARM ELF header; with the runner it
            # carries the SDK's NBT ABI note, as the packer wants with `runner`.
            elf = bytearray(52)
            elf[:7] = b"\x7fELF\x01\x01\x01"
            if FORM == "native":
                elf[16:20] = b"\x02\x00\x28\x00"
                binary, payload = tmp / "stand-in", bytes(elf)
            else:
                note = struct.pack("<III", 4, 12, 1) + b"NBT\0" + struct.pack("<III", 1, 1, 1)
                struct.pack_into("<HHI", elf, 16, 3, 40, 1)
                struct.pack_into("<I", elf, 28, 52)
                struct.pack_into("<HHH", elf, 40, 52, 32, 1)
                phdr = struct.pack("<IIIIIIII", 4, 84, 0, 0, len(note), len(note), 4, 4)
                binary, payload = tmp / "stand-in.so", bytes(elf) + phdr + note
            binary.write_bytes(payload)
            subprocess.run(["make", "-s", "-C", str(ROOT), "package", f"FORM={FORM}", f"BUILD_DIR={tmp}",
                            f"PACKAGE_INPUT={binary}", f"APP_KEY={key}", f"NBT_MGR_DIR={MGR_DIR}",
                            f"NBT_SDK_DIR={SDK_DIR}", "APP_VERSION=0.1.0", "APP_SEQ=1000"],
                           check=True, capture_output=True)
            out = subprocess.run([str(verify), str(tmp / "lyrics-0.1.0.nbt"), str(public), "lyrics",
                                  "nbt_6.5_armv7"], check=True, capture_output=True, text=True).stdout
            self.assertIn("app=lyrics\n", out)
            self.assertIn("bridge=1.10\n", out)
            self.assertIn("bridge-uses=show,controller\n", out)
            self.assertIn("bridge-optional=status,live-settings,gamepad,touch,service,most,car-data\n", out)
            self.assertIn("bridge-most=rx:*.*.*,tx:82.00.*,tx:24.*.*,", out)
            self.assertIn("entertainment.md.statusMetaInfo", out)


class NoticeTest(unittest.TestCase):
    def test_the_notices_are_current(self):
        if not (SDK_DIR / "tools/third_party_notices.py").exists():
            self.skipTest("no SDK checkout for its notices")
        check = subprocess.run([sys.executable, str(ROOT / "tools/make_notice.py"), "--check"],
                               env=dict(os.environ, NBT_SDK_DIR=str(SDK_DIR)),
                               capture_output=True, text=True)
        if check.returncode and "no picolibc notices" in check.stderr:
            self.skipTest("no NBT toolchain for its notices")
        self.assertEqual(check.returncode, 0, check.stderr)


if __name__ == "__main__":
    unittest.main()
