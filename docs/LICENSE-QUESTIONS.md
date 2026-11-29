# 授权待确认项：给上游与相关作者的信函草稿 / License questions: drafts for upstream authors

这份文件整理了 [THIRD_PARTY.md](../THIRD_PARTY.md) 第 9 节里还没有核实的事项，每一项写成一段可以直接贴进 GitHub issue（或发邮件）的礼貌信函，中英双语。
信里不含任何个人信息，只说明项目、我们已经做的事、想请对方确认的问题。收到回复后请把结论写回 THIRD_PARTY.md 并从待确认清单里划掉。

This file turns the unverified items of section 9 of [THIRD_PARTY.md](../THIRD_PARTY.md) into polite letters that can be pasted into a
GitHub issue (or sent by mail), in Chinese and English. They contain no personal information: only the project, what has already
been done, and what we would like confirmed. When an answer arrives, write it back into THIRD_PARTY.md and cross the item off.

仓库 / Repository: <https://github.com/xyc0677/ajie-firmware>（派生自 `MindReset/read_pico_firmware`，Apache-2.0）

---

## 1. 给上游 MindReset（`MindReset/read_pico_firmware`）/ To the upstream maintainers

**建议发在** 上游仓库的 Issues（标题：*Redistribution of waveform tables, images and vendor PDFs in a derivative firmware*）。

**中文**

你好，谢谢你们做出 Read Pico 固件并以 Apache-2.0 开源。

我基于它做了一个第三方阅读固件 AJie（<https://github.com/xyc0677/ajie-firmware>），保留了 Apache-2.0 许可证，在 README、NOTICE 和 THIRD_PARTY.md 里写明了它是你们项目的修改版，并逐项列出了改动范围和所有第三方来源。整理授权时有三件事我没能自己确认，想请你们帮忙：

1. **墨水屏波形表**（`components/e0470_epaper_waveform/waveforms/*.h`）：头文件说明由面板厂的工具生成。它们随你们的 Apache-2.0 组件一起分发，我继续沿用了，但没有找到面板厂对再分发的说明。请问你们是否得到过面板厂的许可，或者有没有推荐的署名/处理方式？
2. **图片与位图**（`assets/image/*.png`、`main/assets/loading_4bpp.bin`、`main/assets/lock_4bpp.bin`）：除仓库的 Apache-2.0 外没有单独的许可说明。请问这些图片是否也适用 Apache-2.0，原作者是谁，是否需要额外署名？
3. **厂商 PDF 文档**（`components/read_pico_pmu/docs/*.pdf`，电源管理芯片协议说明）：目前我**没有**把它们放进 AJie 的公开仓库，只在文档里指向你们的仓库。如果这些 PDF 允许再分发，请告诉我；不允许的话我就保持现状。

我已经采取的措施：保留原许可证与版权声明；在 NOTICE 里写明修改；波形表没有改动（也知道改动可能影响面板质保）；上述 PDF 没有再分发；任何一项如果你们希望改署名方式或移除，我会马上处理。

谢谢！

**English**

Hello, and thank you for building the Read Pico firmware and releasing it under Apache-2.0.

I made a third-party reading firmware on top of it, AJie (<https://github.com/xyc0677/ajie-firmware>). It keeps the Apache-2.0 license, says in the
README, NOTICE and THIRD_PARTY.md that it is a modified version of your project, and lists the scope of changes and every third-party source. While
collecting the licenses I could not verify three things myself and would be grateful for your help:

1. **E-paper waveform tables** (`components/e0470_epaper_waveform/waveforms/*.h`): the headers say they were generated with the panel vendor's tool. They ship
   inside your Apache-2.0 component and I kept them, but I found no statement from the panel vendor about redistribution. Did you obtain the vendor's
   permission, and is there a credit line or handling you would recommend?
2. **Images and bitmaps** (`assets/image/*.png`, `main/assets/loading_4bpp.bin`, `main/assets/lock_4bpp.bin`): apart from the repository's Apache-2.0 there is
   no individual license statement. Do they fall under Apache-2.0 too, who made them, and is extra credit needed?
3. **Vendor PDF documents** (`components/read_pico_pmu/docs/*.pdf`, the power-management chip protocol): I have **not** put them into AJie's public repository;
   the docs only point to your repository. If redistribution is allowed please let me know; otherwise I will keep it that way.

What I have already done: kept the original license and copyright notices; stated the modifications in NOTICE; left the waveform tables unchanged (I know
changing them can affect the panel warranty); not redistributed the PDFs. If you would like a different credit or any item removed, I will change it promptly.

Thank you!

---

## 2. 给字体作者（ChillDuanSans / 寒蝉端黑）/ To the font authors

**建议发在** `Warren2060/ChillDuanSans` 的 Issues（标题：*Using a subset of ChillDuanSans as a built-in font: OFL Reserved Font Name question*）。

**中文**

你好，谢谢你们的寒蝉端黑，它的字形在小尺寸墨水屏上非常清晰。

我在一个开源阅读固件（<https://github.com/xyc0677/ajie-firmware>，Apache-2.0）里使用了 ChillDuanSans VF v1.30 的一个**字符子集**（静态字重 600 实例，约 8900 个字，GB2312、常用符号、假名和 JLPT 汉字），作为内置界面与阅读字体。按 SIL OFL 1.1 的要求，我做了这些事：

- 随固件附带完整的 OFL 全文和版权声明（`sdcard/fonts/OFL.txt`）；
- 因为这是修改版，把字体族名改成了 “Read Pico UI”，没有再使用保留字体名 “Duan”；
- 在 THIRD_PARTY.md 里写明来源、版本、上游 Source Han Sans（Adobe）与 Figtree，以及改动方式（子集化、实例化）。

想请你们确认一个细节：子集字体的 `name` 表里仍保留着原版权字符串，其中提到保留字体名 “Duan” 和 “Source”，以及描述字符串 “Source Han Sans / Souce Sans SC x Figtree”。族名已经改了，我理解这符合 OFL 1.1 第 3 条，但想问问你们是否认可，或者希望我把这些字符串改成别的写法。

谢谢！

**English**

Hello, and thank you for ChillDuanSans: its shapes stay very clear on small e-paper screens.

An open-source reading firmware (<https://github.com/xyc0677/ajie-firmware>, Apache-2.0) uses a **character subset** of ChillDuanSans VF v1.30 (a static weight-600
instance, about 8,900 glyphs: GB2312, common symbols, kana and JLPT kanji) as its built-in UI and reading font. To follow the SIL OFL 1.1 I did the following:

- ship the full OFL text and copyright lines with the firmware (`sdcard/fonts/OFL.txt`);
- renamed the family to "Read Pico UI" because it is a modified version, so the Reserved Font Name "Duan" is no longer used as the name;
- recorded the source, version, upstream Source Han Sans (Adobe) and Figtree, and how it was modified (subsetting, instancing) in THIRD_PARTY.md.

One detail I would like you to confirm: the subset's `name` table still contains the original copyright strings, which mention the Reserved Font Names "Duan"
and "Source" and the description string "Source Han Sans / Souce Sans SC x Figtree". The family name is changed, and I believe this satisfies OFL 1.1 section 3,
but I would like to know whether you agree, or whether you would rather have those strings written differently.

Thank you!

---

## 3. 给 CrossMux 作者（`0x1abin/crossmux`）/ To the CrossMux authors

**建议发在** CrossMux 的 Issues 或 Discussions（标题：*Credit for code ported into AJie*）。

**中文**

你好，谢谢 CrossMux。

AJie（<https://github.com/xyc0677/ajie-firmware>）移植了 CrossMux 里 MIT 许可的几部分：`lib/WeReadWebApi`（微信读书客户端的协议、请求签名、Cookie 处理，用 C 为设备重写了 XHTML 探测与 EPUB 打包）、`lib/SloppyDigits`（手写风格数字）、中国日历/黄历的宜忌词库与日支规则，以及黄历表盘的版面思路。我们保留了 MIT 许可证和全部版权行（`components/weread/LICENSE-CrossMux-MIT.txt`），并在 THIRD_PARTY.md 里逐项写明了来源文件和改动方式。

想请你们确认两件事：1) 署名方式是否合适，有没有希望补充的版权人或链接；2) “祭典”改成“祭祀”这类词库的小改动，需不需要在文件里标注得更明确。如果你们希望我们改变署名位置或措辞，我们会照办。

谢谢！

**English**

Hello, and thank you for CrossMux.

AJie (<https://github.com/xyc0677/ajie-firmware>) ports several MIT-licensed parts of CrossMux: `lib/WeReadWebApi` (the WeRead client protocol, request signing and cookie handling; the
XHTML probing and EPUB packaging were rewritten in C for the device), `lib/SloppyDigits` (hand-drawn digits), the Chinese almanac word pools and day-branch rule, and
the layout idea of the almanac face. We kept the MIT license and every copyright line (`components/weread/LICENSE-CrossMux-MIT.txt`) and describe each source file and
how it was changed in THIRD_PARTY.md.

Two things I would like to confirm: 1) whether the way we credit you is right, and whether you want more copyright holders or links added; 2) whether small word-pool edits
(for example "祭典" changed to "祭祀") should be marked more explicitly in the files. If you would like the credit placed or worded differently, we will change it.

Thank you!

---

## 4. 其他在“待确认”清单里、但不需要写信的项 / Items that need no letter

- **微信读书客户端的使用条款**（THIRD_PARTY.md 第 9 节第 4 项）：这是对商业服务非官方接口的使用，条款由该服务自己决定，项目与它无关联；需要的话由项目所有者自己判断风险，并在 README 中提示。
- **运行时联网服务的条款**（第 5 项）：天气、汇率、行情、书目录等，每次改用新服务前请重新核对一次条款。
- **汉字笔顺与 JMdict 日语词书数据**（第 6 项）：署名与相同方式共享义务已经写在 `ajie-words` 仓库里；如果以后把数据放进本仓库，要把它们的许可证文件一起带过来。
