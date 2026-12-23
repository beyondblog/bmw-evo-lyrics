# SPDX-License-Identifier: MPL-2.0
"""The background service against a stand-in for NBT Manager's MOST bridge
(with the instrument cluster's terminal, an AuxiliaryInput that answers its
questions and a CarPlay player whose track time ticks) and car-data files: it
finds the song's title in the media FBlocks' messages, shows it on the
cluster, follows it line by line, scrolls a long line to the left once (or
shows it in pages), gives way to the navigation and takes the panel off when
it ends; it tells playing from paused by the player's track time and a song
from another by its TrackPosition, and its log says where texts arrive, not
what they say or a message's bytes."""

import os
from pathlib import Path
import re
import select
import signal
import socket
import struct
import subprocess
import tempfile
import threading
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
APP = Path(os.environ.get("NBT_LYRICS_APP", ROOT / "build/nbt-lyrics-host"))

SELF, CLUSTER, NAVIGATION, AUX = 0x2101, 0x0101, 0x2033, 0x0180
STATE, REGISTRY, MESSAGE, RESULT, SEND = 0x01, 0x02, 0x03, 0x04, 0x81
HEADER = struct.Struct("<BBBBHHBBHIIHH")
# A message's bytes in a log line: the hex dump 0.3.5 wrote ("01 00 4f 60 ...").
HEX_DUMP = re.compile(r"\b(?:[0-9a-f]{2} ){5,}")


def message(src, dst, fblock, inst, fkt, op, data=b""):
    return HEADER.pack(1, MESSAGE, 0, op, src, dst, fblock, inst, fkt, 0, 0, len(data), 0) + data


def utf16(text):
    return b"\x00" + text.encode("utf-16-be") + b"\x00\x00"


def text16(handle, text):
    return struct.pack(">H", handle) + utf16(text)


def latin(handle, text):
    return struct.pack(">H", handle) + b"\x01" + text.encode() + b"\x00"


def track(title, artist="歌手"):
    """AuxiliaryInput's track information (CE4) as the fake bus has it."""
    return b"\x01" + utf16(title) + utf16(artist)


class Bridge:
    """NBT Manager's end of NBT_MOST_FD: a cluster that answers, an
    AuxiliaryInput 24.53 whose track information (CE4) is `self.track`, and
    CarPlay's player 24.70, whose track time (C8E) ticks twice a second while
    `self.ticking` and whose TrackPosition (434) is `self.position`, sent when
    asked (Get) or when `self.position` is set with `move()`."""

    def __init__(self, sizes, answer=True):
        self.app_end, self.end = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.sizes, self.answer = sizes, answer
        self.calls, self.questions, self.sends, self.lock = [], [], [], threading.Lock()
        self.track = None  # (title, artist) the media FBlock answers with
        self.ticking, self.ticks, self.ticked_at = False, 0, 0.0
        self.position = None  # 24.70's TrackPosition payload
        self.running = True
        self.thread = threading.Thread(target=self.run, daemon=True)

    def start(self):
        self.end.send(struct.pack("<BBBBBBHI", 1, STATE, 0, 0, 0, 0, 0, 0))  # detached first
        self.end.send(struct.pack("<BBBBBBHI", 1, STATE, 0, 0, 4, 0, SELF, 0))
        entries = [(0x5000, 0x0100), (CLUSTER, 0x8200), (AUX, 0x2453), (AUX, 0x2470), (0x0100, 0x0301)]
        self.end.send(struct.pack("<BBBBI", 1, REGISTRY, 0, 0, len(entries))
                      + b"".join(struct.pack("<HH", a, k) for a, k in entries))
        self.thread.start()

    def status(self, fkt, payload, inst=0x53):
        """A Status of the media FBlock, as the bus would bring it."""
        self.end.send(message(AUX, 0xFFFF, 0x24, inst, fkt, 0xC, payload))

    def move(self, position):
        """The player's TrackPosition changes (another song), and says so."""
        self.position = position
        self.status(0x434, position, inst=0x70)

    def tick(self):
        if self.ticking and time.monotonic() - self.ticked_at >= 0.5:
            self.ticked_at = time.monotonic()
            self.ticks += 1
            self.status(0xC8E, struct.pack(">IHI", 0, self.ticks, 225), inst=0x70)

    def run(self):
        while self.running:
            self.tick()
            ready, _, _ = select.select([self.end], [], [], 0.05)
            if not ready:
                continue
            try:
                record = self.end.recv(8192)
            except OSError:
                return
            (version, kind, _, op, src, dst, fblock, inst, fkt, _, request, length, _) = HEADER.unpack_from(record)
            data = record[24:24 + length]
            assert (version, kind, src, dst) == (1, SEND, 0, 0), record.hex()
            assert len(record) == 24 + length
            self.end.send(struct.pack("<BBBBIB3x", 1, RESULT, 0, 0, request, 0))
            if fblock != 0x82:
                with self.lock:
                    self.questions.append((fblock, inst, fkt, op))
                    self.sends.append((fblock, inst, fkt, op, bytes(data)))
                if fblock == 0x24 and inst == 0x53 and fkt == 0xCE4 and op == 1 and self.track:
                    self.status(0xCE4, track(*self.track))
                if fblock == 0x24 and inst == 0x70 and fkt == 0x434 and op == 1 and self.position is not None:
                    self.status(0x434, self.position, inst=0x70)
                continue
            assert (fblock, inst, op) == (0x82, 0, 6), record.hex()
            with self.lock:
                self.calls.append((time.monotonic(), fkt, data))
            if not self.answer:
                continue
            handle = struct.unpack_from(">H", data)[0]
            if fkt == 0xC04:
                if handle in self.sizes:
                    reply = message(CLUSTER, SELF, 0x82, 0, fkt, 0xD, data + struct.pack(">HH", *self.sizes[handle]))
                else:
                    reply = message(CLUSTER, SELF, 0x82, 0, fkt, 0xF, b"\x06\x01")
            else:
                reply = message(CLUSTER, SELF, 0x82, 0, fkt, 0xD, data)
            self.end.send(reply)

    def taken(self):
        with self.lock:
            calls, self.calls = self.calls, []
        return calls

    def wait_for(self, predicate, timeout=10.0):
        """Calls up to and including the first one `predicate` accepts."""
        seen, deadline = [], time.monotonic() + timeout
        while time.monotonic() < deadline:
            for call in self.taken():
                seen.append(call)
                if predicate(call[1], call[2]):
                    return seen
            time.sleep(0.02)
        raise AssertionError("not sent; saw " + ", ".join(f"{f:03x}:{d.hex()}" for _, f, d in seen[-40:]))

    def close(self):
        self.running = False
        self.thread.join(timeout=2)
        self.end.close()
        self.app_end.close()


@unittest.skipUnless(os.access(APP, os.X_OK), f"{APP} not built")
class ServiceTest(unittest.TestCase):
    CLASSIC = {5: (176, 126), 6: (176, 126)}
    PLANE = {0x1F: (221, 158), 0x20: (221, 158)}

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)
        self.cds = self.dir / "cds"
        self.cds.mkdir()

    def launch(self, bridge, caps="service,most,live-settings", **settings):
        data = self.dir / "data"
        data.mkdir(exist_ok=True)
        env = {k: v for k, v in os.environ.items() if not k.startswith("NBT_") and not k.startswith("LYRICS_")}
        env.update({"NBT_LAUNCH": "user", "NBT_ROLE": "service", "NBT_DATA_DIR": str(data),
                    "NBT_BRIDGE_CAPS": caps, "NBT_MOST_FD": str(bridge.app_end.fileno())})
        if "car-data" in caps:
            env["NBT_CDS_DIR"] = str(self.cds)
        env.update({"NBT_SETTING_" + k.upper(): v for k, v in settings.items()})
        self.log = open(self.dir / "log", "w+")
        self.addCleanup(self.log.close)
        proc = subprocess.Popen([str(APP)], stdout=subprocess.DEVNULL, stderr=self.log, env=env,
                                pass_fds=(bridge.app_end.fileno(),))
        self.addCleanup(lambda: proc.poll() is None and proc.kill())
        self.addCleanup(bridge.close)
        bridge.start()
        return proc

    def logged(self):
        self.log.flush()
        return (self.dir / "log").read_text()

    def report(self):
        return (self.dir / "data" / "report").read_text()

    def wait_logged(self, text, timeout=10.0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if text in self.logged():
                return
            time.sleep(0.05)
        self.fail(f"{text!r} not logged:\n" + self.logged()[-3000:])

    def wait_report(self, text, timeout=10.0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                if text in self.report():
                    return self.report()
            except FileNotFoundError:
                pass
            time.sleep(0.05)
        self.fail(f"{text!r} not reported:\n" + self.logged()[-3000:])

    def test_a_title_from_the_media_fblock_follows_line_by_line(self):
        bridge = Bridge(self.CLASSIC)
        bridge.track = ("第一句歌词", "歌手")
        proc = self.launch(bridge, most_query="on")
        # Asked for its track information, it answers: the panel and the line.
        seen = bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "第一句歌词")))
        calls = [(f, d) for _, f, d in seen]
        self.assertIn((0x204, bytes([0, 1, 1])), calls)  # the panel on
        self.assertIn((0x210, text16(3, "")), calls)  # the short fields empty
        self.assertIn((0x220, bytes([0, 5])), calls)  # the pictures cleared
        self.assertIn((0x24, 0x53, 0xCE4, 1), bridge.questions)
        self.assertIn((0x24, 0x53, 0x434, 1), bridge.questions)
        log = self.logged()
        self.assertIn("MOST registry: 5 FBlocks", log)
        self.assertIn("media FBlock in the registry: 24.53", log)
        self.assertIn("new MOST text 24.53.CE4 #1 (op c, from 0180, 21 bytes, encoding 00)", log)
        self.assertIn("showing source most 24.53.CE4 #1 (automatic)", log)
        self.assertIn("cluster text: 10 cells, fits:", log)

        # The next line, as the phone sends it.
        bridge.status(0xCE4, track("第二句歌词"))
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "第二句歌词")))
        report = self.wait_report("\t第二句歌词\t第一句歌词\n")
        # The line shown, and the one before it for the screen.
        self.assertIn("S\tmost 24.53.CE4 #1\tauto\t第二句歌词\t第二句歌词\t第一句歌词\n", report)
        self.assertIn("\nM\t0\t-\t00000000\n", report)  # no player ticks
        self.assertTrue(report.startswith("R\t") and report.endswith("E\n"))

        # The navigation draws: silence, and the line waits.
        bridge.taken()
        bridge.end.send(message(NAVIGATION, CLUSTER, 0x82, 0, 0x21D, 6, bytes([0, 5, 0, 0, 3, 1, 0, 1, 0, 1])))
        time.sleep(0.2)
        bridge.status(0xCE4, track("第三句"))
        time.sleep(1.0)
        self.assertEqual(bridge.taken(), [])
        self.assertIn("another client draws on the cluster", self.logged())

        proc.send_signal(signal.SIGTERM)
        self.assertEqual(proc.wait(timeout=10), 0, self.logged())
        self.assertFalse((self.dir / "data" / "report").exists())

    def test_the_log_says_where_texts_arrive_not_what_they_say(self):
        """Seen by the app store's review: 0.3.5 logged messages' bytes and
        whole PPS objects. The log names a text's place and length; the texts,
        the car data's values and the registry's list only in the debug log,
        and a message's bytes nowhere. (The title probe of this debug build
        logs texts and bytes on purpose: off here, as in the store's build.)"""
        (self.cds / "nbt-bridge1-cds-entertainment.md.statusMetaInfo").write_text(
            '1 {"title":"Secret car data","artist":"X"}\n')
        bridge = Bridge(self.CLASSIC)
        bridge.track = ("一句秘密的歌词", "歌手")
        self.launch(bridge, caps="service,most,live-settings,car-data", most_query="on", probe="off")
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "一句秘密的歌词")))
        bridge.ticking = True
        self.wait_logged(f"media player: 24.70 at {AUX:04x} (its track time)")
        bridge.move(b"\x00\x01\x02\x03\x04\x05\x06\x07")
        bridge.end.send(message(0x2024, AUX, 0x24, 0x70, 0x200, 0, b"\x02\x03\x04\x05\x06\x07"))
        self.wait_logged("media command seen: 24.70.200 op 0, 6 bytes, from 2024")
        self.wait_logged("car data entertainment.md.statusMetaInfo: read, ")
        self.wait_logged("cluster text: 14 cells, fits:")
        time.sleep(1)
        log = self.logged()
        for secret in ("一句秘密的歌词", "歌手", "Secret car data", "registry: 01.00"):
            self.assertNotIn(secret, log)
        self.assertIsNone(HEX_DUMP.search(log), log)
        self.assertNotIn("02030405", log)

    def test_the_debug_log_has_the_texts_but_no_bytes(self):
        (self.cds / "nbt-bridge1-cds-entertainment.md.statusMetaInfo").write_text('1 {"title":"Car data"}\n')
        bridge = Bridge(self.CLASSIC)
        bridge.track = ("第一句歌词", "歌手")
        self.launch(bridge, caps="service,most,live-settings,car-data", most_query="on", debug_log="on",
                    probe="off")
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "第一句歌词")))
        self.wait_logged("new MOST text 24.53.CE4 #1: '第一句歌词'")
        self.wait_logged("cluster text: '第一句歌词' (10 cells, fits:")
        self.wait_logged('car data entertainment.md.statusMetaInfo: {"title":"Car data"}')
        self.wait_logged("registry: 01.00@5000 82.00@0101 24.53@0180 24.70@0180 03.01@0100")
        self.wait_logged("MOST 24.53.CE4 op c 0180>ffff 21 bytes")
        self.assertIsNone(HEX_DUMP.search(self.logged()), self.logged())

    def test_a_most_title_on_the_plane_and_the_end_takes_it_off(self):
        bridge = Bridge(self.PLANE)
        proc = self.launch(bridge, most_query="off")
        bridge.status(0xCE4, track("Hello from a phone", "Someone"))
        seen = bridge.wait_for(lambda f, d: (f, d) == (0x210, latin(0x1A, "Hello from a phone")))
        calls = [(f, d) for _, f, d in seen]
        self.assertIn((0x204, bytes([0, 0x17, 1])), calls)
        self.assertEqual(bridge.questions, [])  # setting Ask the media FBlocks off

        # A Chinese line: UTF-16 on the plane too.
        bridge.status(0xCE4, track("你好 世界", "Someone"))
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(0x1A, "你好 世界")))

        # The track information emptied: the panel is given back.
        bridge.status(0xCE4, b"\x01")
        seen = bridge.wait_for(lambda f, d: (f, d) == (0x204, bytes([0, 0x17, 0])))
        calls = [(f, d) for _, f, d in seen]
        self.assertIn((0x210, latin(0x1A, "")), calls)
        self.assertIn("the panel is taken off the cluster", self.logged())

        bridge.status(0xCE4, track("Again", "Someone"))
        bridge.wait_for(lambda f, d: (f, d) == (0x210, latin(0x1A, "Again")))
        proc.send_signal(signal.SIGTERM)
        self.assertEqual(proc.wait(timeout=10), 0, self.logged())
        time.sleep(0.2)
        calls = [(f, d) for _, f, d in bridge.taken()]
        self.assertEqual(calls[-1], (0x204, bytes([0, 0x17, 0])))  # the panel off, last
        self.assertIn((0x210, latin(0x1A, "")), calls)

    def field_texts(self, bridge, seconds):
        """The field's texts the cluster got in `seconds`, each with its time, repeats left out."""
        texts, end = [], time.monotonic() + seconds
        while time.monotonic() < end:
            for t, f, d in bridge.taken():
                if f == 0x210 and d[:2] == bytes([0, 2]) and (not texts or texts[-1][1] != d):
                    texts.append((t, d))
            time.sleep(0.02)
        return texts

    def test_a_long_line_scrolls_to_the_left(self):
        line = "这是一句很长很长的歌词用来测试滚动"  # 17 characters, the field 9 wide
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, long="fast", most_query="off")  # 250 ms a step
        bridge.status(0xCE4, track(line))
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, line[:9])))
        start = time.monotonic()
        texts = self.field_texts(bridge, 5.5)
        frames = [text16(2, line[k:k + 9]) for k in range(1, 9)]
        # Once through to its end, which then stays: not again from the start.
        self.assertEqual([d for _, d in texts], frames, self.logged()[-2000:])
        self.assertGreater(texts[0][0] - start, 0.9)  # held at its start first
        steps = [b[0] - a[0] for a, b in zip(texts, texts[1:])]
        self.assertTrue(all(0.15 < s < 0.5 for s in steps), steps)
        self.assertIn("cluster text: 34 cells, scrolls: 8 steps", self.logged())

    def test_long_lines_in_pages(self):
        line = "这是一句很长很长的歌词用来测试滚动"
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, long="pages", width="8", most_query="off")
        bridge.status(0xCE4, track(line))
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, line[:8])))
        start = time.monotonic()
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, line[8:16])), timeout=5)
        self.assertGreater(time.monotonic() - start, 2.5)
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, line[16:])), timeout=5)
        self.assertEqual(self.field_texts(bridge, 4), [])  # the last page stays

    def test_more_texts_than_room_are_logged_once(self):
        """Seen on a car (0.2.1, with PPS): more texts than the table holds
        pushed each other out and were logged as new every half second."""
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, most_query="off")
        bridge.wait_for(lambda f, d: f == 0xC04)
        for _ in range(2):
            for inst in range(120):
                bridge.end.send(message(0x0102, 0xFFFF, 0x31, inst, 0x434, 0xC,
                                        b"\x00\x05\x12" + f"text {inst}".encode() + b"\0"))
                time.sleep(0.002)
            time.sleep(0.5)
        self.wait_logged("new MOST text 31.00.434 #1")
        time.sleep(1)
        news = [l for l in self.logged().splitlines() if "new MOST text" in l]
        self.assertEqual(len(news), len(set(news)), "\n".join(news[:20]))
        self.assertLessEqual(len(news), 120)

    def test_car_data_is_read_and_a_pinned_source_of_0_2_is_forgotten(self):
        (self.cds / "nbt-bridge1-cds-entertainment.md.statusMetaInfo").write_text(
            '1 {"title":"From car data","artist":"X"}\n')
        (self.dir / "data").mkdir()
        (self.dir / "data" / "choice").write_text("cds entertainment.md.statusMetaInfo.title\n")
        bridge = Bridge(self.CLASSIC)
        # The title probe (this debug build) logs car data's values: off.
        self.launch(bridge, caps="service,most,live-settings,car-data", most_query="off", probe="off")
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "From car data")))
        self.wait_logged("car data entertainment.md.statusMetaInfo: read, ")
        self.assertNotIn("From car data", self.logged())
        self.assertIn("showing source cds entertainment.md.statusMetaInfo.title (automatic)", self.logged())
        self.assertIn("the source pinned by 0.2 is forgotten: automatic", self.logged())
        self.assertFalse((self.dir / "data" / "choice").exists())

    def test_the_player_plays_while_its_track_time_ticks(self):
        """CarPlay's player is the AuxiliaryInput instance whose track time
        ticks: playing while it does, paused once it has not for 2.5 s; its
        TrackPosition tells one song from another (asked for when the player
        is new). The screen's report carries it."""
        bridge = Bridge(self.PLANE)
        self.launch(bridge, most_query="off")
        bridge.position = b"\x00\x00\x00\x01"
        bridge.status(0xCE4, track("风吹过山岗"))
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(0x1A, "风吹过山岗")))
        self.wait_report("\nM\t0\t-\t00000000\n")  # no player yet
        bridge.ticking = True
        self.wait_logged(f"media player: 24.70 at {AUX:04x} (its track time)")
        report = self.wait_report("\nM\t1\tPlaying\t")
        first = re.search(r"\nM\t1\tPlaying\t([0-9a-f]{8})\n", report)
        deadline = time.monotonic() + 5
        while (not first or first.group(1) == "00000000") and time.monotonic() < deadline:
            time.sleep(0.1)
            first = re.search(r"\nM\t1\tPlaying\t([0-9a-f]{8})\n", self.report())
        self.assertTrue(first and first.group(1) != "00000000", self.report())
        self.assertIn((0x24, 0x70, 0x434, 1), bridge.questions)  # its song asked for

        # The track time stops: paused, after 2.5 s.
        bridge.ticking = False
        stopped = time.monotonic()
        self.wait_report(f"\nM\t1\tPaused\t{first.group(1)}\n", timeout=6)
        self.assertGreater(time.monotonic() - stopped, 1.9)
        self.wait_logged("paused, with no command seen on MOST in the 5000 ms before")
        # It ticks again: playing.
        bridge.ticking = True
        self.wait_report(f"\nM\t1\tPlaying\t{first.group(1)}\n", timeout=3)
        self.wait_logged("playing, with no command seen on MOST in the 2500 ms before")

        # Another TrackPosition: another song.
        bridge.move(b"\x00\x00\x00\x02")
        self.wait_logged("another song, with no command seen on MOST in the 2500 ms before")
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline and f"\nM\t1\tPlaying\t{first.group(1)}\n" in self.report():
            time.sleep(0.05)
        self.assertRegex(self.report(), r"\nM\t1\tPlaying\t[0-9a-f]{8}\n")
        self.assertNotIn(f"\nM\t1\tPlaying\t{first.group(1)}\n", self.report())
        # Another instance's TrackPosition is not the player's song.
        news = self.logged().count("another song")
        bridge.status(0x434, b"\x00\x00\x00\x09", inst=0x53)
        time.sleep(1)
        self.assertEqual(self.logged().count("another song"), news)
        # The line stays what the cluster shows: the track text.
        self.assertIn("\t风吹过山岗\t", self.report())

    def test_play_pause_next_and_previous_learned_and_tried(self):
        """A command iDrive sends the player, followed by a pause (its track
        time stopping), is learned; the screen's presses go to the player and
        are checked against its track time and TrackPosition."""

        def press(kind):
            (self.dir / "data" / "command").write_text(f"{int(time.monotonic() * 1000)} {kind}\n")

        def sent(fkt, data, op=0, timeout=5.0):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                with bridge.lock:
                    if (0x24, 0x70, fkt, op, data) in bridge.sends:
                        return
                time.sleep(0.05)
            self.fail(f"24.70.{fkt:03X} {data.hex()} not sent: {bridge.sends}\n" + self.logged()[-2000:])

        bridge = Bridge(self.PLANE)
        bridge.position = b"\x00\x00\x00\x01"
        self.launch(bridge, most_query="off")
        bridge.wait_for(lambda f, d: f == 0xC04)
        # No player yet: a press says so.
        press("next")
        self.wait_logged("control next: no media player seen yet")
        bridge.ticking = True
        self.wait_logged(f"media player: 24.70 at {AUX:04x} (its track time)")
        self.wait_report("\nM\t1\tPlaying\t")

        # iDrive pauses: its command, then the track time stops.
        bridge.end.send(message(0x2024, AUX, 0x24, 0x70, 0x200, 0, b"\x02"))
        bridge.ticking = False
        self.wait_logged("media command seen: 24.70.200 op 0, 1 bytes, from 2024")
        self.wait_logged("control pause: 200 0 02 (iDrive sent it, then paused), kept", timeout=6)
        self.assertEqual((self.dir / "data" / "controls").read_text(), "pause 200 0 02\n")

        # Play: the first candidate, iDrive's "hu:play", and it works.
        press("play")
        sent(0xCCF, b"\x01hu:play\x00")
        bridge.ticking = True
        self.wait_logged("control play worked: playing after")
        self.wait_logged("control play: CCF 0 0168753a706c617900 (it worked), kept")

        # Next: iDrive's own on a car (the track position stepped up) does
        # nothing here, the second candidate works.
        time.sleep(0.4)  # presses closer than 300 ms are one
        press("next")
        sent(0x434, b"\x00\x00\x00\x01", op=3)
        self.wait_logged("control next: no effect in 3 s (434 3 00000001); next time another command", timeout=6)
        press("next")
        sent(0xC90, b"")
        # The phone goes to the next song; asked twice a second, the player
        # tells its new TrackPosition.
        asked = sum(1 for q in bridge.questions if q == (0x24, 0x70, 0x434, 1))
        bridge.position = b"\x00\x00\x00\x02"
        self.wait_logged("control next worked: another song after")
        self.assertGreater(sum(1 for q in bridge.questions if q == (0x24, 0x70, 0x434, 1)), asked)
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline and "next" not in (self.dir / "data" / "controls").read_text():
            time.sleep(0.05)
        self.assertEqual((self.dir / "data" / "controls").read_text(),
                         "play CCF 0 0168753a706c617900 ok\npause 200 0 02\nnext C90 0 - ok\n")
        self.assertRegex(self.wait_report("\tnext\tworked\t"), r"\nK\t\d+\tnext\tworked\t1\n")

    def test_the_source_setting_limits_the_automatic_choice(self):
        (self.cds / "nbt-bridge1-cds-entertainment.md.statusMetaInfo").write_text('1 {"title":"From car data"}\n')
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, caps="service,most,live-settings,car-data", source="cds", most_query="off")
        bridge.status(0xCE4, track("From MOST"))
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "From car data")))
        time.sleep(1)
        self.assertNotIn((0x210, text16(2, "From MOST")), [(f, d) for _, f, d in bridge.taken()])
        self.assertIn("source cds,", self.logged())

    def test_a_stored_pps_source_is_automatic(self):
        """0.3.5's choice "pps" is no longer one: the service takes it as auto."""
        (self.cds / "nbt-bridge1-cds-entertainment.md.statusMetaInfo").write_text('1 {"title":"From car data"}\n')
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, caps="service,most,live-settings,car-data", source="pps", most_query="off")
        bridge.status(0xCE4, track("From MOST"))
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "From MOST")))
        self.assertIn("source auto (stored: no longer a choice),", self.logged())

    def test_the_demo_shows_lines_by_themselves(self):
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, demo="on", most_query="off")
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "演示：第一句歌词")))
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "Demo: a short line")), timeout=6)
        line = "第三句比较长，看看仪表上的文字向左滚动"
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, line[:9])), timeout=6)
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, line[-9:])), timeout=8)  # through to its end

    def test_a_players_track_text_is_a_candidate(self):
        """A media FBlock's text (here a player's, 31): kept, and shown when
        its function looks like the track's."""
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, most_query="off")
        bridge.wait_for(lambda f, d: f == 0xC04)
        payload = b"\x00\x05" + b"\x12Song title\x00"
        bridge.end.send(message(0x0102, 0xFFFF, 0x31, 0x02, 0x434, 0xC, payload))
        self.wait_logged(f"new MOST text 31.02.434 #1 (op c, from 0102, {len(payload)} bytes, encoding 12)")
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "Song title")))

    # --- The title probe (this debug build, setting Title probe log). ---

    def probe_lines(self):
        """The probe's lines in the log, without the tag."""
        return [l.split("] ", 1)[1] for l in self.logged().splitlines() if "] probe" in l]

    def test_the_title_probe_logs_where_a_title_changes(self):
        """On by default: a MOST key's texts each time they change, in or
        outside 0.3.6's receive policy, car data's values, the source shown."""
        (self.cds / "nbt-bridge1-cds-entertainment.md.statusMetaInfo").write_text('1 {"title":"From car data"}\n')
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, caps="service,most,live-settings,car-data", most_query="off")
        bridge.wait_for(lambda f, d: f == 0xC04)
        self.wait_logged(", title probe on")
        self.wait_logged('probe cds entertainment.md.statusMetaInfo "{\\"title\\":\\"From car data\\"}"')
        bridge.status(0xCE4, track("第一句歌词"))
        self.wait_logged('probe text 24.53.CE4 in-policy op c "第一句歌词 | 歌手"')
        bridge.status(0xCE4, track("第一句歌词"))  # the same again: not logged
        bridge.status(0xCE4, track("第二句歌词"))
        self.wait_logged('probe text 24.53.CE4 in-policy op c "第二句歌词 | 歌手"')
        self.assertEqual(sum(1 for l in self.probe_lines() if l.startswith("probe text 24.53.CE4")), 2)
        # Outside the policy: a player's CE4 (31 sends only 200 and 434 in it).
        bridge.end.send(message(0x0102, 0xFFFF, 0x31, 0x02, 0xCE4, 0xC, b"\x00\x05\x12Song title\x00"))
        self.wait_logged('probe text 31.02.CE4 outside op c "Song title"')
        # A long one: 80 characters, then "...".
        bridge.status(0xCE4, track("la " * 30, ""))
        self.wait_logged('probe text 24.53.CE4 in-policy op c "' + ("la " * 30)[:80] + '"...')
        self.assertTrue(any(re.fullmatch(r"probe showing (most|cds) \S.*", l) for l in self.probe_lines()),
                        self.probe_lines())

    def test_the_title_probe_shows_the_audio_file_infos_bytes_and_the_song(self):
        """AuxIn_CurrentAudioFileInfo (24 C9D): its first 48 bytes and its
        length, once per payload; a TrackPosition's bytes; the player's
        state and its songs."""
        bridge = Bridge(self.CLASSIC)
        bridge.position = b"\x00\x00\x00\x01"  # asked for once the player is known
        self.launch(bridge, most_query="off")
        bridge.wait_for(lambda f, d: f == 0xC04)
        payload = bytes(range(60))
        bridge.status(0xC9D, payload, inst=0x70)
        head = " ".join(f"{b:02x}" for b in payload[:48])
        self.wait_logged(f"probe hex 24.70.C9D in-policy op c 60 bytes: {head} ...")
        bridge.status(0xC9D, payload, inst=0x70)
        bridge.status(0xC9D, b"\x01\x02\x03", inst=0x70)
        self.wait_logged("probe hex 24.70.C9D in-policy op c 3 bytes: 01 02 03")
        self.assertEqual(sum(1 for l in self.probe_lines() if l.startswith("probe hex 24.70.C9D")), 2)
        # C9D made 24.70 the player: paused until its track time ticks.
        self.wait_logged("probe song 24.70 paused")
        self.wait_logged("probe hex 24.70.434 in-policy op c 4 bytes: 00 00 00 01")
        bridge.ticking = True
        self.wait_logged("probe song 24.70 playing")
        time.sleep(0.5)
        bridge.move(b"\x00\x00\x00\x02")
        self.wait_logged("probe song 24.70 another song")
        bridge.ticking = False
        deadline = time.monotonic() + 6
        while time.monotonic() < deadline and self.probe_lines().count("probe song 24.70 paused") < 2:
            time.sleep(0.05)
        self.assertEqual(self.probe_lines().count("probe song 24.70 paused"), 2, self.probe_lines())
        self.assertEqual(self.probe_lines().count("probe song 24.70 playing"), 1, self.probe_lines())

    def test_the_title_probe_keeps_to_30_lines_in_10_s(self):
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, most_query="off")
        bridge.wait_for(lambda f, d: f == 0xC04)
        for i in range(50):
            bridge.end.send(message(0x0102, 0xFFFF, 0x40, 0x01, 0x123, 0xC, utf16(f"Line {i}")))
        self.wait_logged("lines dropped", timeout=14)
        lines = self.probe_lines()
        at = next(i for i, l in enumerate(lines) if l.endswith(" lines dropped"))
        limited = [l for l in lines[:at] if not l.startswith(("probe song ", "probe 30s:", "probe: "))]
        self.assertEqual(len(limited), 30, lines)
        dropped = int(re.fullmatch(r"probe: (\d+) lines dropped", lines[at]).group(1))
        self.assertGreaterEqual(dropped, 20)

    def test_the_title_probe_off_is_silent(self):
        (self.cds / "nbt-bridge1-cds-entertainment.md.statusMetaInfo").write_text('1 {"title":"From car data"}\n')
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, caps="service,most,live-settings,car-data", most_query="off", probe="off")
        bridge.wait_for(lambda f, d: f == 0xC04)
        bridge.status(0xCE4, track("第一句歌词"))
        bridge.status(0xC9D, b"\x01\x02\x03\x04", inst=0x70)
        bridge.position = b"\x00\x00\x00\x01"
        bridge.ticking = True
        self.wait_logged(f"media player: 24.70 at {AUX:04x}")
        self.wait_report("\nM\t1\tPlaying\t")
        bridge.wait_for(lambda f, d: f == 0x210 and d[:2] == bytes([0, 2]) and len(d) > 3)
        time.sleep(1)
        self.assertIn(", title probe off", self.logged())
        self.assertEqual(self.probe_lines(), [])
        self.assertIsNone(HEX_DUMP.search(self.logged()), self.logged())

    def test_a_silent_cluster_gets_nothing_shown(self):
        bridge = Bridge({}, answer=False)
        proc = self.launch(bridge, demo="on")
        time.sleep(2.5)
        calls = bridge.taken()
        self.assertTrue(calls and all(f == 0xC04 for _, f, _ in calls), calls)
        self.assertIn("the cluster gave no picture size", self.logged())
        proc.send_signal(signal.SIGTERM)
        self.assertEqual(proc.wait(timeout=10), 0, self.logged())
        self.assertEqual(bridge.taken(), [])


if __name__ == "__main__":
    unittest.main()
