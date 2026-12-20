<!-- SPDX-License-Identifier: MPL-2.0 -->
# Lyrics for NBT Manager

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

## How it finds the title

A background service (the `service` capability) watches, at once:

| Source | What | Key in the log and on the screen |
| --- | --- | --- |
| MOST | The strings in every message on the bus; every 20 s a Get of TrackInformation 0x434 and iAP2 0xCE4 from AuxiliaryInput (24) and the players (31, 32) | `most 24.53.CE4 #1` |
| PPS | QNX publish/subscribe objects under `/pps` and `/var/pps` (`LYRICS_PPS_ROOTS`); the media-like ones read twice a second | `pps /pps/…#title` |
| Car data | NBT Manager's `entertainment.*` texts | `cds entertainment.md.statusMetaInfo` |

Each text found is a candidate with a score (by its source and name) and a
count of its changes. The automatic choice prefers a text that changed in the
last ten minutes, then the score; the driver can choose one on the screen.
Long texts are shown in parts (`Characters at a time`, `Seconds per part`).

The screen: **Now** (the cluster's text, the source, the cluster's state, the
traffic), **Sources** (every candidate; choose one or Automatic), **Log** (the
last 48 events). The service reports to the screen through a file; the choice
goes back through another in the application's data folder.

The car test, in Chinese: [docs/car-test.zh.md](docs/car-test.zh.md).

## Build

Next to this repository: `../sdk` at `release/sdk.ref` with its submodules,
and `../manager`. Host packages: EGL/GLES development files, Python with
fonttools and pillow, `zstd`; `fonts-noto-cjk` to remake the fonts.

```sh
make -C ../sdk toolchain                            # once
make -j"$(nproc)" host test test-asan check-static-init
make -j"$(nproc)" native native-check
make APP_KEY=keys/lyrics-signing-key.pem package    # build/lyrics-0.1.0.nbt
```

`make text` remakes `src/text.*` and the fonts from `text/*.txt` and
`tools/lyrics_chars.txt`; `make notice` remakes `legal/NOTICE.txt`.

### Your own key

```sh
openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:3072 -out keys/lyrics-signing-key.pem  # keep it private
openssl pkey -in keys/lyrics-signing-key.pem -pubout -out release/developer-public.pem
```

`keys/` is ignored by git. Add `release/developer-public.pem` on the car
through the phone app (Car › Manage › Developer keys); a car accepts updates
only with the key that signed the first install.

## Licence

MPL-2.0 ([LICENSE](LICENSE)); the fonts in `src/fonts` OFL-1.1. Third-party
notices: [legal/NOTICE.txt](legal/NOTICE.txt). Not affiliated with or endorsed
by BMW AG.
