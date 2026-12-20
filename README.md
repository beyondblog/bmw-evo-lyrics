<!-- SPDX-License-Identifier: MPL-2.0 -->
<p align="center"><img src="release/icon.svg" alt="" height="96"></p>

<h1 align="center">Lyrics for NBT Manager</h1>

The playing track's title on the instrument cluster of a BMW with an NBT Evo
(iDrive 6) head unit. Phone music apps with "car lyrics" (CarPlay) send the
current line of the lyrics as the track's title, so the cluster shows the
lyrics line by line.

A native application for [NBT Manager](https://github.com/NBTFoundry/manager)
on the [NBT App SDK](https://github.com/NBTFoundry/sdk), built like
[bmw-evo-compass](https://github.com/beyondblog/bmw-evo-compass): it writes on
the cluster's navigation panel through the HUDTerminal FBlock (MOST 82/00) and
gives way to the car's navigation.

> Modifying head-unit software can brick it: see [DISCLAIMER.md](DISCLAIMER.md).
> Use it parked.

On a BMW F30 (NBT Evo, 6WB cluster), with CarPlay and a music app's car
lyrics on: the lyrics line on the cluster, and the music page on the screen
(artwork, song, the previous and current lines, progress, a simulated
waveform, previous / play-pause / next).

![The lyrics line on the instrument cluster](docs/assets/car-cluster.jpg)

![The music page on the head unit's screen](docs/assets/car-screen.jpg)

## How it finds the title

A background service (the `service` capability) watches, at once:

| Source | What | Key in the log and on the screen |
| --- | --- | --- |
| MOST | The strings in every message on the bus; every 20 s a Get of TrackInformation 0x434 and iAP2 0xCE4 from AuxiliaryInput (24) and the players (31, 32) | `most 24.53.CE4 #1` |
| PPS | QNX publish/subscribe objects under `/pps` and `/var/pps` (`LYRICS_PPS_ROOTS`); the media-like ones read twice a second | `pps /pps/…#title` |
| Car data | NBT Manager's `entertainment.*` texts | `cds entertainment.md.statusMetaInfo` |

Each text found is a candidate with a score (by its source and name) and a
count of its changes. The automatic choice prefers a text that changed in the
last ten minutes, then the score.
A line wider than the field (`Width in Chinese chars`, 9 by default; Latin letters count half) moves to the left a character at a time: held 1.2 s at its start, a step every 0.4 s (`Long lines`: fast 0.25 s, slow 0.6 s, or pages of 3 s), then its end stays until the next line (no loop).

## The screen: a music page

From CarPlay's `nowplaying` PPS object the service also reads the song (with
car lyrics on, `MediaItemArtist` is "artist — song"), the app, playing or
paused, the position and length, and the artwork's id and size. It reports
all of it, with the lyric line and the one before, to the screen through a
file (in `/dev/shmem` on the car), at once when the line changes.

The screen (`src/player.cpp`) is LVGL objects of its own on a `Surface`: the
artwork (or a gradient with a note), the app and its state, the song, artist
and album, the line before (dim), the line now (large, sliding in), a
waveform and the progress with its times. The waveform is made up
(`music::wave`): no sound reaches an application. The lyrics draw with Noto
Sans SC (GB2312, Big5's common characters, kana, Latin...) cut by
`tools/make_ttf.py` into `assets/fonts` and carried as package assets, with
LVGL's Tiny TTF; without assets, with the bitmap fonts built in.

The buttons (previous, play/pause, next; the knob, a push, a tap, a tilt)
go to the service through a file and over MOST to the AuxiliaryInput player
whose track time ticks (`src/control.hpp`): the command iDrive sends before
the song pauses, plays or changes is learned, candidates are tried
otherwise, each press is checked against the song, and what works is kept.
BACK closes the application. The language is NBT Manager's (iDrive's when
Automatic) or the `Language` setting's.

The artwork: iAP2 names it only by id and size, so the service looks for a
file of that size under `/dev/shmem`, `/tmp`, `/var/tmp`, `/fs/tmpfs` and
`/var` (`LYRICS_ART_ROOTS`) and logs what it finds; the screen decodes JPEG
or PNG with [stb_image](https://github.com/nothings/stb) (`third_party/stb`).

The car test, in Chinese: [docs/car-test.zh.md](docs/car-test.zh.md).

## Build

Next to this repository: `../sdk` at `release/sdk.ref` with its submodules,
and `../manager`. Host packages: EGL/GLES development files, Python with
fonttools and pillow, `zstd`; `fonts-noto-cjk` to remake the fonts. Clone with
`--recursive` (or `git submodule update --init`) for `third_party/stb`.

```sh
make -C ../sdk toolchain                            # once
make -j"$(nproc)" host test test-asan check-static-init
make -j"$(nproc)" native native-check
make APP_KEY=keys/compass-signing-key.pem package   # build/lyrics-0.3.5.nbt
```

`make text` remakes `src/text.*` and the fonts from `text/*.txt` and
`tools/lyrics_chars.txt`; `make ttf` remakes `assets/fonts`; `make notice`
remakes `legal/NOTICE.txt`.

### The key

Signed with the same developer key as bmw-evo-compass
(`release/developer-public.pem`, fingerprint `2e7e 0e68 201e 965b`), so a car
that has Compass needs no new key. `keys/` is ignored by git. A package built
elsewhere can be signed again with only openssl:

```sh
sh tools/resign.sh build/lyrics-0.3.5.nbt keys/compass-signing-key.pem
```

## Licence

MPL-2.0 ([LICENSE](LICENSE)); the fonts in `src/fonts` and `assets/fonts`
OFL-1.1; stb_image MIT or public domain. Third-party
notices: [legal/NOTICE.txt](legal/NOTICE.txt). Not affiliated with or endorsed
by BMW AG.
