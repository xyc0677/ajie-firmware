# AJie

**Languages:** [English](README.md) | [简体中文](README.zh-CN.md)

AJie is an open-source reading firmware for the **Read Pico (小纸 Pico)** e-paper board: an ESP32-S3 with a 4.7"
684×1216 16-gray e-ink panel, a capacitive touch panel and a TF card slot. It started from the board maker's open
firmware and grew into a full e-book reader with a flat "Blocks" interface, plus a set of small apps.

It is an independent personal project and is **not affiliated with the board maker**. It is an early release; please
expect rough edges, and tell me what breaks.

> **License:** Apache-2.0 (see [LICENSE](LICENSE)). AJie is derived from
> [MindReset/read_pico_firmware](https://github.com/MindReset/read_pico_firmware) (Apache-2.0) and uses other open
> source projects. Every source and license is listed in **[THIRD_PARTY.md](THIRD_PARTY.md)** and [NOTICE](NOTICE).

## Hardware

| | |
| --- | --- |
| Board | Read Pico / 小纸 Pico (ESP32-S3, 16 MB flash, 8 MB Octal PSRAM) |
| Display | 4.7" E0470A01, 684×1216, 16-gray e-paper, driven through [epdiy](https://github.com/vroland/epdiy) |
| Input | CST836U two-point touch, three touch keys below the screen, power key (via the PMU) |
| Sensors / misc | SC7A20H accelerometer, buzzer, CW32L010 power-management MCU with RTC, TF card, Wi-Fi |

Other boards are not supported.

## Features

**Reading**
- EPUB, TXT (UTF-8 / GBK), CBZ, image folders and scanned PDF. Covers are extracted and cached.
- Typesetting: font, size, line and paragraph spacing, margins, indent, letter spacing, justification, line-start/end
  punctuation rules, hanging punctuation, automatic TXT layout, vertical text, Simplified/Traditional conversion.
  Every option can be saved **per book**.
- Reading backgrounds (plain, grid, image border), footnote popups for EPUB, search, bookmarks, highlights and notes,
  word lookup with a vocabulary list, reading plans, auto page turn, shake to turn, touch lock, rotation.
- Page turns by touch, swipe, the three keys, or the power key (click = next, double click = previous). Custom tap
  zones. Page-turn animations (ripple, slide, wipe styles, curl) are optional; default is off.
- Two refresh styles (crisp black-and-white, or soft gray), periodic ghost cleaning, and a global night (inverted) mode.
- Footer hints: chapter or whole-book time and pages remaining.
- Reading progress sync with KOReader sync servers, WeRead (微信读书) shelf and offline download, OPDS libraries, WebDAV.

**Library and home**
- Cover wall or list shelf, status filters, pinyin search, several shelves, optional extra TF-card folder as a shelf.
- Home with a continue-reading card, date card, switchable widget cards, and a reading journal (stats, calendar, notes).
- Screensavers: cover, poem of the day, almanac, calendar page, block mosaic, reading ticket, photo, transparent-image.

**Apps and tools**
- Study: vocabulary trainer (English exam books, JLPT), flash cards, poems, character stroke order, idiom chain, formulas.
- Games: 2048, Tetris, Sokoban, Klotski, Minesweeper, Sudoku, Gomoku, Chinese chess, Solitaire, Nonogram, 24.
- Tools: calculator, unit and currency converter, timer, stopwatch, pomodoro, metronome, to-dos, notes, ledger, habits,
  countdowns, calendar with lunar dates and solar terms, weather, sketch pad.
- Wi-Fi book transfer web page, USB mass storage, Calibre wireless, backup and restore.

**System**
- Multi-user profiles, kid mode, PIN lock, themes inside the Blocks style, low-battery policy.
- Dual OTA slots with automatic rollback, safe mode, crash reports, online updates with release notes.
- Short-press power key wakes from deep sleep; Wi-Fi, accounts and reading data survive firmware updates.

## Build

Requires [ESP-IDF v6.1](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/get-started/index.html).

```bash
. ~/esp/esp-idf-v6.1/export.sh
idf.py build
```

The built-in font is generated from the full ChillDuanSans VF (SIL OFL 1.1, not included here because of its size).
`main/assets/builtin.ttf` is already generated; only if you change UI text do you need
`python3 tools/gen_builtin_font.py` and the VF at `tools/fonts/ChillDuanSansVF.ttf` (download and SHA-256 are in
[sdcard/README.md](sdcard/README.md)).

Host-side tests and a UI preview that renders screens without a board are under `tools/` (`tools/run_host_tests.sh`,
`tools/ajie_preview/run.sh`).

## Flash

**Web installer (easiest):** open <https://veradroid.wenjin.jp/ajie> in Chrome or Edge over USB.

**USB, from source:** use the script, which writes five segments and verifies the asset image first:

```bash
tools/flash_ajie.sh [serial-port] [build-dir]
```

> **Do not flash a merged whole-flash image.** AJie keeps settings, Wi-Fi, accounts and reading progress in NVS and
> the internal library in its own partition. A merged image fills `0x9000–0x10000` with `0xFF` and wipes NVS. Always
> write the five segments: bootloader `0x0`, partition table `0x8000`, app `0x10000`, otadata `0xD10000`,
> assets `0xD20000`.

Back up the original firmware before the first flash (`esptool read-flash`), so you can go back.

## Online update

Once flashed, the device checks an update manifest (default
`https://veradroid.wenjin.jp/static/ajie/update.json`, configurable or empty to disable) at most once a day. When a newer
version exists it shows the release notes and lets you choose **Update now**, **Later**, or **Skip this version**. The
download is verified with SHA-256, written to the other OTA slot, and rolled back automatically if the new firmware
fails to start. See [docs/ONLINE-UPDATE.md](docs/ONLINE-UPDATE.md). Updating the bootloader itself needs the web
installer or USB.

## Repository layout

| Path | What |
| --- | --- |
| `main/` | Firmware: app loop, display, UI kit, book engine, applications |
| `components/` | Board support, chip drivers, epdiy fork, waveform tables, WeRead client, asset partition |
| `tools/` | Generators (font, icons, data), host tests, previews, packaging scripts |
| `docs/` | Changelog, display and typesetting notes, online-update guide |
| `web-install/` | Web installer page (firmware files are not stored in the repository) |
| `partitions_16M.csv` | Partition table (dual OTA, library, assets, coredump, extra NVS) |

## Credits

AJie stands on a lot of open-source work: the Read Pico firmware and drivers by MindReset, epdiy, ESP-IDF, CrossMux
(WeRead client, hand-drawn digits, almanac and achievements logic), stb, TJpgDec, the ChillDuanSans / Source Han Sans /
Figtree fonts, OpenCC, pypinyin, and the ECDICT, chinese-poetry, chinese-xinhua, JMdict and hanzi-writer data sets.
See [THIRD_PARTY.md](THIRD_PARTY.md) for names, licenses and links, and for the items still waiting to be confirmed.

Changing panel waveforms can void the board's warranty; the waveform tables are not meant to be hand-edited.

## License

Apache License 2.0 for AJie's own code and for the upstream firmware it is derived from. Third-party parts keep their
own licenses (LGPL-3.0 for the epdiy fork, MIT, SIL OFL 1.1, public domain and others); see
[THIRD_PARTY.md](THIRD_PARTY.md).
