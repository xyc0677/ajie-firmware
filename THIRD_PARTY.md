# Third-party notices and provenance / 第三方来源与授权

AJie is an independent, community-made firmware for the Read Pico (小纸 Pico) e-paper board. It is a **modified
derivative of the board maker's open-source firmware** and bundles, links or draws on several other open-source
projects and data sets. This file lists every one I could verify, where it comes from, under which license, and how
it is used here. Items I could not verify are listed separately at the end under "To be confirmed".

AJie 是为小纸 Pico（Read Pico）墨水屏开发板做的社区阅读固件，**基于板卡厂商的开源出厂固件修改而来**，
并使用或参考了若干开源项目与数据集。本文件逐项列出已核实的来源、许可证和在本项目中的用法；
没能核实的单独列在文末“待确认”。

AJie's own code is licensed under **Apache-2.0** (see [LICENSE](LICENSE) and [NOTICE](NOTICE)); new files carry
`SPDX-FileCopyrightText: 2026 ajie` and `SPDX-License-Identifier: Apache-2.0`. Third-party parts keep their own
licenses as listed below. / AJie 自己写的代码使用 Apache-2.0；第三方部分保持各自许可证。

Legend / 用法说明: **verbatim** = included unmodified; **modified** = included with changes; **ported** = logic
rewritten from the cited source with attribution; **ideas only** = no code used; **runtime data** = downloaded by the
device at run time, not part of this repository; **build-time** = fetched by the build, not redistributed here.

---

## 1. Upstream firmware this project is derived from / 上游固件

| Item | Source | License | How it is used |
| --- | --- | --- | --- |
| **read_pico_firmware** (Read Pico factory demo firmware, board support, PMU host, chip drivers, EPUB/TXT reader core, transfer web server, search, GBK, ZIP/EPUB parsing) | <https://github.com/MindReset/read_pico_firmware> by Shenzhen MindReset Technology Co., Ltd. and contributors. This repository was started from commit `6a247cc`. | Apache-2.0 | **modified.** AJie keeps the upstream directory layout, the board-support and driver components, the reader core and the transfer stack, and builds a new UI, new reader features and many applications on top. Files that come from upstream keep their `SPDX-FileCopyrightText: 2026 mindreset` header. The upstream `LICENSE` is kept unchanged. |

Main areas that are AJie's own work: the Blocks-style UI (`main/ui/ajie_*`), home / shelf / journal / settings pages,
screensavers, reading statistics, multi-user and kid mode, typesetting options, image pipeline improvements,
the application suite (games, study tools, widgets, feeds), online update, reliability features, and host-side tests.
上游之外的主要自研部分：方块风格界面、首页/书架/手帐/设置、屏保、阅读统计、多用户与儿童模式、排版选项、图片管线、
各类应用（游戏、学习、小组件、订阅）、在线更新、可靠性机制与主机测试。

Upstream also ships Read Pico documentation at <https://dot.mindreset.tech/docs/read_0>. "Read Pico", "小纸 Pico" and
"MindReset" are names of the board and its maker, used here only to say which hardware this firmware runs on. This
project is not affiliated with or endorsed by MindReset.

---

## 2. Components in `components/`

| Component | Origin | License | Use |
| --- | --- | --- | --- |
| `epdiy` | Trimmed fork of <https://github.com/vroland/epdiy> v2.0.0 (see `components/epdiy/README.md` for the list of local changes: I2S path removed, board and display definitions replaced) | **LGPL-3.0-or-later** (`components/epdiy/LICENSE`) | modified. See the LGPL note in §8. |
| `e0470_epaper_waveform` | MindReset, <https://github.com/mindreset/e0470_epaper_waveform> | Apache-2.0 | modified in this repository (trimmer, follow-DU, 8-gray tables). The waveform data tables are panel-vendor data, see §9 item 1. |
| `read_pico` (board support) | MindReset, <https://github.com/mindreset/read_pico> | Apache-2.0 | modified |
| `read_pico_pmu` (CW32L010 PMU host) | MindReset, <https://github.com/mindreset/read_pico_pmu> | Apache-2.0 | modified (long-press latch, click counting) |
| `read_pico_transfer` (Wi-Fi book transfer server) | MindReset (upstream firmware) | Apache-2.0 | modified (AJie web pages, device callbacks) |
| `read_pico_search` | MindReset; pinyin table generated from **pypinyin** (<https://github.com/mozillazg/python-pinyin>, wheel v0.55.0, copyright 2016 mozillazg, 闲耘) | Matcher and generator: Apache-2.0; pinyin dictionary data: **MIT** (`components/read_pico_search/LICENSE.pypinyin`) | verbatim data table |
| `continuous_du` | MindReset, <https://github.com/mindreset/continuous_du>; design credits Modos Labs Glider/Caster and the E0470A01 reference (see header) | Apache-2.0 | modified (ripple / per-pixel start phases added) |
| `cst836u`, `sc7a20h`, `sy7636a`, `fca9555` (chip drivers) | MindReset, `github.com/mindreset/<name>` | Apache-2.0 | verbatim or lightly modified |
| `pwm_audio` | Trimmed copy of Espressif `pwm_audio` from <https://github.com/espressif/esp-iot-solution> (© 2022-2024 Espressif Systems) | Apache-2.0 | modified |
| `weread` | Ported from **CrossMux** `lib/WeReadWebApi`, <https://github.com/0x1abin/crossmux>; see `components/weread/LICENSE-CrossMux-MIT.txt` for the full notice (© 2025 Dave Allie, © 2026 FreeInk, © 2026 EEGO A4 Template Firmware contributors, © 2025 CrossPoint Reader organization) | **MIT** | ported (protocol, request signing, cookie handling, XHTML probing, EPUB packaging rewritten in C for the device) |
| `ajie_assets` | AJie | Apache-2.0 | own work |

## 3. ESP-IDF and managed components (build-time)

| Item | Source | License | Use |
| --- | --- | --- | --- |
| **ESP-IDF** v6.1 | <https://github.com/espressif/esp-idf> | Apache-2.0 (the SDK also contains lwIP, mbedTLS, FreeRTOS, newlib and other third-party parts under their own licenses; see ESP-IDF's `COPYRIGHT.md`) | build-time. The firmware binary contains ESP-IDF code. |
| `espressif/cjson` 1.7.19~2 (cJSON, © 2009-2017 Dave Gamble and cJSON contributors) | <https://components.espressif.com/components/espressif/cjson> | MIT | build-time (pulled by the IDF component manager; versions pinned in `dependencies.lock`) |
| `espressif/esp_tinyusb` 3.0.1 + TinyUSB (© 2012-2026 hathach) | <https://components.espressif.com/components/espressif/esp_tinyusb> | Apache-2.0 (esp_tinyusb), MIT (TinyUSB) | build-time (USB mass storage) |
| `espressif/qrcode` 0.2.0 (wraps Project Nayuki QR Code generator) | <https://components.espressif.com/components/espressif/qrcode> | Apache-2.0 (wrapper), MIT (qrcodegen) | build-time (Wi-Fi QR code) |

The `managed_components/` directory is not part of this repository; `idf.py build` downloads it.

## 4. Vendored source files in `main/`

| File(s) | Source | License | Use |
| --- | --- | --- | --- |
| `main/book/vendor/stb_image.h` v2.30 | <https://github.com/nothings/stb> (Sean Barrett and contributors) | MIT or public domain (dual, notice at the end of the header) | verbatim; JPEG/PNG only |
| `main/book/vendor/tjpgd.c/.h` (TJpgDec R0.03) | via Espressif esp_jpeg <https://github.com/espressif/idf-extra-components/tree/master/esp_jpeg/tjpgd>; original © ChaN | ChaN's permissive notice, kept in `tjpgd.c` | modified (marked `AJie` in `tjpgd.c`) |
| `main/font/stb_truetype.h` v1.26 | <https://github.com/nothings/stb> | public domain / MIT | verbatim |
| `main/ui/ajie_sloppy.c/.h` | Ported from CrossMux `lib/SloppyDigits` (MIT, copyright holders as in §2 `weread`); CrossMux credits the glyph data to `nclock`'s `alphabets.ts` | MIT (full text in the header of `ajie_sloppy.c`) | ported |
| `main/ui/ajie_almanac_face.c/.h` | Layout follows CrossMux `ChineseCalendarFace` | MIT | layout reference; code written here |
| `main/ajie_lunar.c` almanac yi/ji word pools and day-branch rule | Ported from CrossMux `ChineseAlmanac.cpp` ("祭典" replaced by "祭祀") | MIT | ported |
| `main/ajie_achievements.c/.h` achievement table and wording | Ported from CrossMux `AchievementsStore` (4 bookmark entries dropped) | MIT | ported |
| `main/ajie_stats.c/.h` goal streaks, session threshold, time-left estimate | Ported from CrossMux `ReadingStatsStore` | MIT | ported |
| `main/ajie_kosync.c/.h` document id (partial MD5) and comparison | Ported from CrossMux `lib/KOReaderSync` (© 0x1abin); the sync protocol is KOReader's | MIT | ported |
| `main/ajie_feeds.c/.h`, `main/ajie_epubw.h` | Browsing flow follows CrossMux `OpdsBookBrowserActivity` and KOReader's OPDS plugin; EPUB packaging follows the structure of `components/weread/weread_epub.c` | MIT (CrossMux) | ideas + structure; code written here |
| `main/ui/datamatrix.c/.h`, `main/book/gbk*.{c,h}`, `main/book/zip_reader.*` | MindReset upstream | Apache-2.0 | verbatim or modified |
| `main/book/ajie_zhconv_table.h` (Simplified/Traditional) | Generated by `tools/gen_ajie_zhconv.py` from **OpenCC** character and phrase tables (<https://github.com/BYVoid/OpenCC>, © BYVoid) | Apache-2.0 | derived data table |
| `main/book/book_cjk_table.h` (Big5 and JIS X 0208 to Unicode) | Generated by `tools/gen_cjk_tables.py`, which only exports what the Python standard library's `big5` and `euc_jp` codecs decode (Python Software Foundation License; the mappings themselves are published character-set tables) | PSF License for the generator's input; the table is plain data | derived data, used by `main/book/book_enc.c` |
| `main/book/book_enc.c`, `book_formats.c`, `book_fmt*.c` (MOBI/AZW3 including the HUFF/CDIC decoder and the INDX/NCX/KF8 index readers, FB2, HTML, Markdown, RTF, DOCX readers) | Written for this project. File-format knowledge comes from public specifications: the MobileRead Wiki pages on the MOBI/PalmDOC format, EXTH headers, the HUFF/CDIC compression and the INDX/NCX/skeleton/fragment index records, the FictionBook 2.0 schema, the RTF and Office Open XML specifications. No third-party parser code is used | Apache-2.0 (this project) | own code |
| `main/book/book_comic.c` (text-PDF extraction part), `main/book/book_fmt_pdf.c` | Written for this project from the PDF 1.7 specification (ISO 32000-1: cross-reference tables and streams, object streams, content-stream text operators, ToUnicode CMaps). No third-party PDF library is used. The MacRoman and Windows-1252 upper-half tables are plain character-set data exported from the Python standard library's `mac_roman` and `cp1252` codecs | Apache-2.0 (this project); the specification is not redistributed | own code |
| Lunar calendar year table (`ajie_lunar.c`) | Compressed form of the Hong Kong Observatory 1900-2100 Gregorian/lunar conversion tables (calendar facts); the solar-term solver is original code | no third-party code | own implementation; table cross-checked against ICU with `tools/ajie_lunar_oracle.swift` |
| `main/apps/app_ajie_klotski.c` level table | 39 classic layouts from `src/hrd-games.json` of <https://github.com/jeantimex/Klotski> via `tools/gen_ajie_klotski.py` | MIT | derived data |
| `main/apps/app_ajie_convert.c` unit factors | NIST SP 811 and the Chinese statutory market-unit conversions (public facts) | n/a | facts |

## 5. Fonts

| Item | Source | License | Use |
| --- | --- | --- | --- |
| **Built-in UI/reading font** `main/assets/builtin.ttf` | A glyph subset of **ChillDuanSans VF v1.30** (寒蝉端黑, © 2023 ChillType, Reserved Font Name "Duan"; release <https://github.com/Warren2060/ChillDuanSans/releases/tag/v1.30>), itself built on **Source Han Sans** (© 2014-2021 Adobe, Reserved Font Name "Source"; kana/bopomofo/ideographs by Ryoko Nishizuka, Latin/Greek/Cyrillic by Paul D. Hunt, Hangul by Sandoll Communications) and **Figtree** (© 2022 The Figtree Project Authors, <https://github.com/erikdkennedy/figtree>) | **SIL Open Font License 1.1** (`sdcard/fonts/OFL.txt` keeps the full text and copyright lines) | modified (subset, static wght 600 instance, regenerated by `tools/gen_builtin_font.py`). To comply with the Reserved Font Names, the subset is renamed **"Read Pico UI"**; the original copyright and license strings are kept in its `name` table. |
| Optional TF-card fonts downloaded on the device | 霞鹜文楷 Lite (<https://github.com/lxgw/LxgwWenKai-Lite>), 朱雀仿宋 (<https://github.com/TrionesType/zhuque>), 寒蝉端黑 VF, 得意黑 (<https://github.com/atelier-anchor/smiley-sans>) | SIL OFL 1.1 each | runtime data (not in this repository); the device downloads them from public CDNs on request |

OFL note: the OFL does not allow selling a font by itself and requires derivatives to keep the license and avoid the
Reserved Font Names; both are followed. The full VF font (16 MB) is **not** included in this public repository; the
generation script expects it at `tools/fonts/ChillDuanSansVF.ttf` (download link and SHA-256 are in `sdcard/README.md`).

## 6. Data sets (used by the device at run time, hosted separately)

The word books, idiom library and study data are not stored in this repository. The device downloads them on request
from <https://github.com/xyc0677/ajie-words>, which carries its own license files and attribution.
词书、成语库和学习数据不在本仓库内，设备按需从 `xyc0677/ajie-words` 下载，该仓库自带许可与署名文件。

| Data | Source | License |
| --- | --- | --- |
| English word books | **ECDICT** <https://github.com/skywind3000/ECDICT> | MIT |
| Japanese JLPT N5–N1 word books | `jamsinclair/open-anki-jlpt-decks` (MIT; data derived from Jonathan Waller's tanos.co.uk JLPT lists, CC BY), **JMdict** via `scriptin/jmdict-simplified` (EDRDG, CC BY-SA 4.0), example sentences from Tatoeba / Tanaka corpus (CC BY 2.0 FR) | The books are published as **CC BY-SA 4.0** (ShareAlike binds the book files, not the firmware) |
| Idiom chain library (24,590 four-character idioms) | **chinese-xinhua** <https://github.com/pwxcoo/chinese-xinhua> | MIT |
| Poems (school must-recite lists, Tang/Song anthologies, Thousand Poets) | **chinese-poetry** <https://github.com/chinese-poetry/chinese-poetry>, text converted with OpenCC | MIT (`tools/ajie_study_data/LICENSE.chinese-poetry`) |
| Stroke-order data (6,767 characters) | **hanzi-writer-data** <https://github.com/chanind/hanzi-writer-data> (Make Me a Hanzi) | **Arphic Public License**; only the storage format was changed (coordinates quantized), license text and change note ship with the data |
| Formula quick-reference | Compiled by the author from standard textbook knowledge | CC BY 4.0 |
| `main/assets/poems.txt` (boot-screen reading poems) | Classical Chinese poems (public-domain texts) | public domain |

## 7. Ideas only (no code copied) / 只借鉴思路，没有复制代码

- **KOReader** (AGPL-3.0): the sync protocol (an open HTTP API), OPDS browsing, newsdownloader (feed limits, full-article fetch), collections. Code is new.
- **Calibre** news fetching (GPL), **Loop Habit Tracker** (GPL-3.0): streak and completion-rate ideas for the habits app. Code is new.
- **KindleUnpack** (GPL-3.0) and **Calibre** (GPL-3.0): read only as format documentation for the MOBI trailing-entry rule and the PalmDOC scheme; the MOBI/AZW3 reader here is new code and copies none of it. KF8 files are read as one HTML stream split at `<html>` parts, without the skeleton/fragment index.
- **TRMNL** (firmware GPL-3.0): implemented from the public API documentation only.
- **weread.koplugin** (AGPL): protocol notes only; no code from it is used (the WeRead client comes from CrossMux, MIT).
- The reading-experience and display research notes under `docs/` cite the sources they used (Glider, epdiy discussions, KOReader guides, W3C CLREQ and others) for ideas and measurements.

## 8. LGPL note (epdiy) / LGPL 说明

`components/epdiy` is LGPL-3.0-or-later and is linked statically into the firmware. This repository contains its
complete corresponding source, including my modifications, and the build instructions, so anyone can rebuild and
reflash a firmware with a modified epdiy (`tools/flash_ajie.sh`). Do not remove `components/epdiy/LICENSE`.

## 9. To be confirmed / 待确认

I could not fully verify the items below. Please do not treat them as settled:

1. **E0470A01 waveform tables** (`components/e0470_epaper_waveform/waveforms/*.h`): the headers say they were generated with the panel vendor's "EPD Waveform Engineering Studio". They are redistributed as part of the Apache-2.0 upstream component, but I could not find a separate statement from the panel vendor about redistribution. The upstream README also warns that changing waveforms can void the warranty.
2. **Upstream images and bitmaps** (`assets/image/*.png`, `main/assets/loading_4bpp.bin`, `main/assets/lock_4bpp.bin`): they come from the upstream repository; I did not find an individual license statement for them beyond the repository's Apache-2.0 `LICENSE`.
3. **Font name table**: the built-in subset's `name` table still contains the copyright strings that mention the Reserved Font Names "Duan" and "Source" (and a description string "Source Han Sans" / "Souce Sans SC x Figtree"). The font family name itself is renamed. I believe this satisfies OFL 1.1 §3, but I have not asked the font authors.
4. **WeRead client**: it talks to an unofficial web interface of a commercial service. The code is MIT (from CrossMux), but use of that service is governed by its own terms; this project is not affiliated with it, and it only reads content the user's account is entitled to.
5. **Online services used at run time** (not code): Open-Meteo (weather; free for non-commercial use, data CC BY 4.0), ExchangeRate-API open endpoint and Frankfurter (exchange rates; attribution is shown on screen), CoinGecko and Twelve Data (user-supplied key), GitHub API, jsDelivr (font and data downloads), Project Gutenberg and Standard Ebooks OPDS feeds, public SNTP servers. Their terms apply to users of those features; I did not re-verify the current terms of each.
6. **Hanzi stroke data** and **JMdict-based Japanese books** carry attribution / ShareAlike duties that live in the `ajie-words` repository; if the data are ever bundled into this repository, copy their license files with them.

7. **Vendor documents**: the PMU protocol datasheets (PDF) shipped with the upstream repository are not redistributed in this repository, because no separate redistribution statement was found; see the upstream project for them.

If you find a missing attribution or a wrong license, please open an issue and it will be fixed. / 如发现遗漏的署名或不准确的许可，请提 issue，会尽快修正。
