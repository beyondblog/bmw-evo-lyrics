# SPDX-License-Identifier: MPL-2.0
"""The background service against a stand-in for NBT Manager's MOST bridge
(with the instrument cluster's terminal and a media FBlock that answers its
questions), a PPS tree in a folder and car-data files: it finds the song's
title wherever it arrives, shows it on the cluster, follows it line by line,
scrolls a long line to the left once (or shows it in pages), gives way to the
navigation and takes the panel off when it ends."""

import os
from pathlib import Path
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


def message(src, dst, fblock, inst, fkt, op, data=b""):
    return HEADER.pack(1, MESSAGE, 0, op, src, dst, fblock, inst, fkt, 0, 0, len(data), 0) + data


def utf16(text):
    return b"\x00" + text.encode("utf-16-be") + b"\x00\x00"


def text16(handle, text):
    return struct.pack(">H", handle) + utf16(text)


def latin(handle, text):
    return struct.pack(">H", handle) + b"\x01" + text.encode() + b"\x00"


class Bridge:
    """NBT Manager's end of NBT_MOST_FD: a cluster that answers, and an
    AuxiliaryInput 24.53 whose track information (CE4) is `self.track`."""

    def __init__(self, sizes, answer=True):
        self.app_end, self.end = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.sizes, self.answer = sizes, answer
        self.calls, self.questions, self.sends, self.lock = [], [], [], threading.Lock()
        self.track = None  # (title, artist) the media FBlock answers with
        self.running = True
        self.thread = threading.Thread(target=self.run, daemon=True)

    def start(self):
        self.end.send(struct.pack("<BBBBBBHI", 1, STATE, 0, 0, 0, 0, 0, 0))  # detached first
        self.end.send(struct.pack("<BBBBBBHI", 1, STATE, 0, 0, 4, 0, SELF, 0))
        entries = [(0x5000, 0x0100), (CLUSTER, 0x8200), (AUX, 0x2453), (0x0100, 0x0301)]
        self.end.send(struct.pack("<BBBBI", 1, REGISTRY, 0, 0, len(entries))
                      + b"".join(struct.pack("<HH", a, k) for a, k in entries))
        self.thread.start()

    def status(self, fkt, payload, inst=0x53):
        """A Status of the media FBlock, as the bus would bring it."""
        self.end.send(message(AUX, 0xFFFF, 0x24, inst, fkt, 0xC, payload))

    def run(self):
        while self.running:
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
                    self.status(0xCE4, b"\x01" + utf16(self.track[0]) + utf16(self.track[1]))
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


def pps_object(name, **attrs):
    return f"@{name}\n" + "".join(f"{k}:{enc}:{v}\n" for k, (enc, v) in attrs.items())


@unittest.skipUnless(os.access(APP, os.X_OK), f"{APP} not built")
class ServiceTest(unittest.TestCase):
    CLASSIC = {5: (176, 126), 6: (176, 126)}
    PLANE = {0x1F: (221, 158), 0x20: (221, 158)}

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)
        self.pps = self.dir / "pps"
        (self.pps / "services/iap2").mkdir(parents=True)
        (self.pps / "system").mkdir(parents=True)
        (self.pps / "system/clock").write_text(pps_object("clock", time=("n", "1")))
        self.cds = self.dir / "cds"
        self.cds.mkdir()

    def launch(self, bridge, caps="service,most,live-settings", **settings):
        data = self.dir / "data"
        data.mkdir(exist_ok=True)
        env = {k: v for k, v in os.environ.items() if not k.startswith("NBT_")}
        env.update({"NBT_LAUNCH": "user", "NBT_ROLE": "service", "NBT_DATA_DIR": str(data),
                    "NBT_BRIDGE_CAPS": caps, "NBT_MOST_FD": str(bridge.app_end.fileno()),
                    "LYRICS_PPS_ROOTS": getattr(self, "pps_roots", str(self.pps)),
                    "LYRICS_ART_ROOTS": getattr(self, "art_roots", str(self.dir / "no-artwork"))})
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
        self.assertIn("registry: 01.00@5000 82.00@0101 24.53@0180 03.01@0100", log)
        self.assertIn("media FBlock in the registry: 24.53", log)
        self.assertIn("new MOST text 24.53.CE4 #1 (op c, from 0180, encoding 00): '第一句歌词'", log)
        self.assertIn("showing source most 24.53.CE4 #1 (automatic)", log)
        self.assertIn("cluster text: '第一句歌词'", log)

        # The next line, as the phone sends it.
        bridge.status(0xCE4, b"\x01" + utf16("第二句歌词") + utf16("歌手"))
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "第二句歌词")))
        self.assertIn("MOST 24.53.CE4 #1: '第二句歌词'", self.logged())
        time.sleep(1.2)
        report = self.report()
        # The line shown, and the one before it for the screen.
        self.assertIn("S\tmost 24.53.CE4 #1\tauto\t第二句歌词\t第二句歌词\t第一句歌词\n", report)
        self.assertIn("\nM\t0\t-\t0\t", report)  # no song from PPS
        self.assertTrue(report.startswith("R\t") and report.endswith("E\n"))

        # The navigation draws: silence, and the line waits.
        bridge.taken()
        bridge.end.send(message(NAVIGATION, CLUSTER, 0x82, 0, 0x21D, 6, bytes([0, 5, 0, 0, 3, 1, 0, 1, 0, 1])))
        time.sleep(0.2)
        bridge.status(0xCE4, b"\x01" + utf16("第三句") + utf16("歌手"))
        time.sleep(1.0)
        self.assertEqual(bridge.taken(), [])
        self.assertIn("another client draws on the cluster", self.logged())

        proc.send_signal(signal.SIGTERM)
        self.assertEqual(proc.wait(timeout=10), 0, self.logged())
        self.assertFalse((self.dir / "data" / "report").exists())

    def test_a_pps_title_on_the_plane_and_the_end_takes_it_off(self):
        (self.pps / "services/iap2/nowplaying").write_text(
            pps_object("nowplaying", title=("", "Hello from a phone"), artist=("", "Someone"), duration=("n", "2000")))
        bridge = Bridge(self.PLANE)
        proc = self.launch(bridge, most_query="off")
        seen = bridge.wait_for(lambda f, d: (f, d) == (0x210, latin(0x1A, "Hello from a phone")))
        calls = [(f, d) for _, f, d in seen]
        self.assertIn((0x204, bytes([0, 0x17, 1])), calls)
        log = self.logged()
        self.assertIn(f"PPS object {self.pps}/services/iap2/nowplaying [media]", log)
        self.assertIn(f"PPS object {self.pps}/system/clock (", log)
        self.assertIn("  | title::Hello from a phone", log)
        self.assertIn(f"showing source pps {self.pps}/services/iap2/nowplaying#title (automatic)", log)
        self.assertEqual(bridge.questions, [])  # setting Ask the media FBlocks off

        # A Chinese line: UTF-16 on the plane too.
        (self.pps / "services/iap2/nowplaying").write_text(
            pps_object("nowplaying", title=("", "你好 世界"), artist=("", "Someone")))
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(0x1A, "你好 世界")))
        self.assertIn(f"PPS {self.pps}/services/iap2/nowplaying#title: '你好 世界'", self.logged())

        # Nothing playing: the panel is given back.
        (self.pps / "services/iap2/nowplaying").write_text(pps_object("nowplaying", title=("", ""), artist=("", "")))
        seen = bridge.wait_for(lambda f, d: (f, d) == (0x204, bytes([0, 0x17, 0])))
        calls = [(f, d) for _, f, d in seen]
        self.assertIn((0x210, latin(0x1A, "")), calls)
        self.assertIn("the panel is taken off the cluster", self.logged())

        (self.pps / "services/iap2/nowplaying").write_text(pps_object("nowplaying", title=("", "Again")))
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
        (self.pps / "services/iap2/nowplaying").write_text(pps_object("nowplaying", title=("", line)))
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, long="fast")  # 250 ms a step
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, line[:9])))
        start = time.monotonic()
        texts = self.field_texts(bridge, 5.5)
        frames = [text16(2, line[k:k + 9]) for k in range(1, 9)]
        # Once through to its end, which then stays: not again from the start.
        self.assertEqual([d for _, d in texts], frames, self.logged()[-2000:])
        self.assertGreater(texts[0][0] - start, 0.9)  # held at its start first
        steps = [b[0] - a[0] for a, b in zip(texts, texts[1:])]
        self.assertTrue(all(0.15 < s < 0.5 for s in steps), steps)
        self.assertIn(f"cluster text: '{line}' (34 cells, scrolls: 8 steps)", self.logged())

    def test_long_lines_in_pages(self):
        line = "这是一句很长很长的歌词用来测试滚动"
        (self.pps / "services/iap2/nowplaying").write_text(pps_object("nowplaying", title=("", line)))
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, long="pages", width="8")
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, line[:8])))
        start = time.monotonic()
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, line[8:16])), timeout=5)
        self.assertGreater(time.monotonic() - start, 2.5)
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, line[16:])), timeout=5)
        self.assertEqual(self.field_texts(bridge, 4), [])  # the last page stays

    def test_more_texts_than_room_are_logged_once(self):
        """Seen on a car: more PPS texts than the table holds, which pushed each
        other out and were logged as new every half second, flooding the log."""
        many = self.pps / "services/multimedia/iap2_wifi"
        many.mkdir(parents=True)
        (many / "nowplaying").write_text(pps_object(
            "nowplaying", MediaItemTitle=("", "这一句是歌词"), PlaybackStatus=("", "Playing"),
            PlaybackElapsedTimeInMilliseconds=("", "185136"), PlaybackSpeed=("", "1.00x"),
            **{f"State{i}": ("", f"state {i}") for i in range(40)}))
        for name in ("renderer", "player", "music"):
            (many / name).write_text(pps_object(name, **{f"Mode{i}": ("", f"mode {i}") for i in range(40)}))
        (many / "location").write_text(pps_object("location", VehicleSpeedData=("", "fast")))
        protocols = self.pps / "config/iap2/protocols"
        protocols.mkdir(parents=True)
        (protocols / "com.bmw.a4a").write_text(pps_object("com.bmw.a4a", match=("", "yes")))
        self.pps_roots = f"{self.pps}:{self.dir}/var-pps"  # the second missing, as on the car
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, most_query="off")
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "这一句是歌词")))
        time.sleep(3)
        log = self.logged()
        news = [l for l in log.splitlines() if "new PPS text" in l]
        self.assertEqual(len(news), len(set(news)), "\n".join(news[:20]))
        self.assertNotIn("PlaybackElapsedTimeInMilliseconds", "\n".join(news))  # numbers: no text
        self.assertNotIn("#PlaybackSpeed", self.report())
        self.assertIn(f"PPS object {many}/location (", log)  # listed
        self.assertNotIn(f"PPS object {many}/location [media]", log)  # not read
        self.assertNotIn(f"PPS object {protocols}/com.bmw.a4a [media]", log)
        self.assertEqual(log.count("cannot be listed"), 1)  # the missing root, once

    def test_car_data_is_read_and_a_pinned_source_of_0_2_is_forgotten(self):
        (self.pps / "services/iap2/nowplaying").write_text(pps_object("nowplaying", title=("", "From PPS")))
        (self.cds / "nbt-bridge1-cds-entertainment.md.statusMetaInfo").write_text(
            '1 {"title":"From car data","artist":"X"}\n')
        (self.dir / "data").mkdir()
        (self.dir / "data" / "choice").write_text("cds entertainment.md.statusMetaInfo.title\n")
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, caps="service,most,live-settings,car-data", most_query="off")
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "From PPS")))  # PPS scores higher
        self.wait_logged('car data entertainment.md.statusMetaInfo: {"title":"From car data","artist":"X"}')
        self.assertIn("the source pinned by 0.2 is forgotten: automatic", self.logged())
        self.assertFalse((self.dir / "data" / "choice").exists())

    def test_the_song_its_progress_and_its_artwork_for_the_screen(self):
        """CarPlay's nowplaying as a car has it (car lyrics on: the title is the
        line, the artist "artist — song"); the artwork found by its size."""
        art = self.dir / "shm" / "iap2" / "artwork"
        art.mkdir(parents=True)
        (art / "other.jpg").write_bytes(b"\xff\xd8\xff" + b"x" * 100)
        (art / "164").write_bytes(b"\xff\xd8\xff\xe0" + b"y" * 1196)
        np = self.pps / "services/multimedia/iap2_wifi"
        np.mkdir(parents=True)

        def song(title, elapsed, status="Playing"):
            (np / "nowplaying").write_text(pps_object(
                "nowplaying", MediaItemTitle=("", title), MediaItemArtist=("", "洪启 — 我想，我想"),
                MediaItemAlbumTitle=("", "一个人的旅行"), PlaybackAppName=("", "波点音乐"),
                PlaybackStatus=("", status), PlaybackElapsedTimeInMilliseconds=("n", str(elapsed)),
                MediaItemPlaybackDurationInMilliseconds=("n", "225000"),
                MediaItemArtworkFileTransferIdentifier=("n", "164"), MediaItemArtworkSize=("n", "1200")))

        song("风吹过山岗", 61000)
        self.art_roots = str(self.dir / "shm")
        bridge = Bridge(self.PLANE)
        self.launch(bridge, most_query="off")
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(0x1A, "风吹过山岗")))
        self.wait_logged("song (first): '我想，我想' by '洪启', album '一个人的旅行', Playing, 1:01 of 3:45, "
                         "app '波点音乐', artwork 164 (1200 bytes), lyrics on: '风吹过山岗'")
        self.wait_logged(f"artwork 164: {art}/164 (JPEG, ff d8 ff e0;")
        song("我想 在每一个清晨", 64000)
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(0x1A, "我想 在每一个清晨")))
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            report = self.report()
            if "\t我想 在每一个清晨\t风吹过山岗\n" in report and f"{art}/164" in report:
                break
            time.sleep(0.1)
        fields = [l for l in report.splitlines() if l.startswith("M\t")][0].split("\t")
        self.assertEqual(fields[1:4], ["1", "Playing", "64000"], report)
        self.assertEqual(fields[5:10], ["225000", "164", "1200", "1", f"{art}/164"], report)
        self.assertEqual(fields[10:], ["我想，我想", "洪启", "一个人的旅行", "波点音乐"], report)
        self.assertIn("S\tpps ", report)
        self.assertIn("\t我想 在每一个清晨\t风吹过山岗\n", report)
        # The lyric line alone does not log the song again.
        songs = [l for l in self.logged().splitlines() if "song (first): '" in l or "song: '" in l]
        self.assertEqual(len(songs), 1, "\n".join(songs))

        song("我想 在每一个清晨", 70000, status="Paused")
        self.wait_logged("song: '我想，我想' by '洪启', album '一个人的旅行', Paused, 1:10 of 3:45")

    def test_play_pause_next_and_previous_learned_and_tried(self):
        """The CarPlay player is the AuxiliaryInput instance whose track time
        ticks; a command iDrive sends it, followed by a pause, is learned;
        the screen's presses go to it and are checked against the song."""
        np = self.pps / "services/multimedia/iap2_wifi"
        np.mkdir(parents=True)

        def song(name, status="Playing", elapsed=30000):
            (np / "nowplaying").write_text(pps_object(
                "nowplaying", MediaItemTitle=("", "一句歌词"), MediaItemArtist=("", "歌手 — " + name),
                PlaybackStatus=("", status), PlaybackElapsedTimeInMilliseconds=("n", str(elapsed)),
                MediaItemPlaybackDurationInMilliseconds=("n", "200000")))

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

        song("第一首")
        bridge = Bridge(self.PLANE)
        self.launch(bridge, most_query="off")
        # No player yet: a press says so.
        self.wait_logged("song (first): '第一首'")
        press("next")
        self.wait_logged("control next: no media player seen yet")
        bridge.status(0xC8E, b"\x00\x00\x00\x02\xd3\x30\x00\x03\xc0\xf0", inst=0x70)
        self.wait_logged(f"media player: 24.70 at {AUX:04x} (its track time)")

        # iDrive pauses: its command, then PPS says Paused.
        bridge.end.send(message(0x2024, AUX, 0x24, 0x70, 0x200, 0, b"\x02"))
        self.wait_logged("media command seen: 24.70 200 0 02 from 2024")
        song("第一首", status="Paused")
        self.wait_logged("control pause: 200 0 02 (iDrive sent it, then paused), kept")
        self.assertEqual((self.dir / "data" / "controls").read_text(), "pause 200 0 02\n")

        # Play: the first candidate, iDrive's "hu:play", and it works.
        press("play")
        sent(0xCCF, b"\x01hu:play\x00")
        song("第一首", status="Playing")
        self.wait_logged("control play worked: playing after")
        self.wait_logged("control play: CCF 0 0168753a706c617900 (it worked), kept")

        # Next: iDrive's own on a car (the track position stepped up) does
        # nothing here, the second candidate works.
        press("next")
        sent(0x434, b"\x00\x00\x00\x01", op=3)
        self.wait_logged("control next: no effect in 3 s (434 3 00000001); next time another command", timeout=6)
        press("next")
        sent(0xC90, b"")
        song("第二首")
        self.wait_logged("control next worked: another song after")
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline and "next" not in (self.dir / "data" / "controls").read_text():
            time.sleep(0.05)
        self.assertEqual((self.dir / "data" / "controls").read_text(),
                         "play CCF 0 0168753a706c617900 ok\npause 200 0 02\nnext C90 0 - ok\n")
        report = self.report()
        self.assertRegex(report, r"\nK\t\d+\tnext\tworked\t1\n")

    def test_the_source_setting_limits_the_automatic_choice(self):
        (self.pps / "services/iap2/nowplaying").write_text(pps_object("nowplaying", title=("", "From PPS")))
        (self.cds / "nbt-bridge1-cds-entertainment.md.statusMetaInfo").write_text('1 {"title":"From car data"}\n')
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, caps="service,most,live-settings,car-data", source="cds", most_query="off")
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "From car data")))

    def test_the_demo_shows_lines_by_themselves(self):
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, demo="on", pps="off", most_query="off")
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "演示：第一句歌词")))
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "Demo: a short line")), timeout=6)
        line = "第三句比较长，看看仪表上的文字向左滚动"
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, line[:9])), timeout=6)
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, line[-9:])), timeout=8)  # through to its end

    def test_strings_anywhere_on_the_bus_are_candidates(self):
        """A message of any FBlock with a text in it: logged and kept, but not
        shown by itself unless its function looks like the track's."""
        bridge = Bridge(self.CLASSIC)
        self.launch(bridge, pps="off", most_query="off")
        bridge.wait_for(lambda f, d: f == 0xC04)
        bridge.end.send(message(0x0102, 0xFFFF, 0x31, 0x02, 0x434, 0xC, b"\x00\x05" + b"\x12Song title\x00"))
        self.wait_logged("new MOST text 31.02.434 #1 (op c, from 0102, encoding 12): 'Song title'")
        bridge.wait_for(lambda f, d: (f, d) == (0x210, text16(2, "Song title")))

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
