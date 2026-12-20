#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""The screen's font files, carried as package assets (assets/fonts): Noto
Sans CJK SC Regular and Bold, cut to the characters a song's lyrics may hold
(GB2312, Big5's common characters, kana, Latin, Greek, Cyrillic, symbols and
full-width forms). The screen draws them with LVGL's Tiny TTF at any size.

  python3 tools/make_ttf.py [--cjk-dir /usr/share/fonts/opentype/noto]

Needs fontTools (pyftsubset). Noto Sans CJK: SIL Open Font License 1.1."""
import argparse
import os
import subprocess
import sys
import tempfile


def code_points():
    cps = set(range(0x20, 0x7F)) | set(range(0xA0, 0x180))
    for lo, hi in ((0x2000, 0x2070), (0x2190, 0x21A0), (0x2460, 0x24A0), (0x2500, 0x2580),
                   (0x25A0, 0x2700), (0x3000, 0x3100), (0xFF00, 0xFFF0), (0x0391, 0x03CA),
                   (0x0401, 0x0452)):
        cps |= set(range(lo, hi))

    def add(codec, high, low):
        for a in high:
            for b in low:
                try:
                    text = bytes([a, b]).decode(codec)
                except UnicodeDecodeError:
                    continue
                cps.update(ord(c) for c in text)

    add("gb2312", range(0xA1, 0xF8), range(0xA1, 0xFF))
    add("big5", range(0xA4, 0xC7), list(range(0x40, 0x7F)) + list(range(0xA1, 0xFF)))
    return sorted(cps)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cjk-dir", default="/usr/share/fonts/opentype/noto")
    parser.add_argument("--out", default="assets/fonts")
    args = parser.parse_args()
    os.makedirs(args.out, exist_ok=True)
    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as f:
        f.write(" ".join("U+%04X" % c for c in code_points()))
        unicodes = f.name
    try:
        for weight in ("Regular", "Bold"):
            src = os.path.join(args.cjk_dir, "NotoSansCJK-%s.ttc" % weight)
            out = os.path.join(args.out, "NotoSansSC-%s.otf" % weight)
            # Index 2 of the collection: Simplified Chinese.
            subprocess.check_call([sys.executable, "-m", "fontTools.subset", src, "--font-number=2",
                                   "--unicodes-file=" + unicodes, "--layout-features=", "--no-hinting",
                                   "--name-IDs=*", "--output-file=" + out])
            print("make_ttf: %s, %d bytes" % (out, os.path.getsize(out)))
    finally:
        os.unlink(unicodes)


if __name__ == "__main__":
    main()
