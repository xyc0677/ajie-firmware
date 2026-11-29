# AJie

**语言：** [English](README.md) | [简体中文](README.zh-CN.md)

AJie 是给 **小纸 Pico（Read Pico）** 墨水屏开发板做的开源阅读固件：ESP32-S3，4.7 寸 684×1216 十六级灰墨水屏，
电容触摸，TF 卡。它从板卡厂商的开源固件起步，现在是一台完整的电子书阅读器，界面是扁平的“方块”风格，
另带一批小应用。

这是个人独立项目，**与板卡厂商无隶属关系**。目前是早期版本，难免有粗糙的地方，欢迎反馈问题。

> **许可证：** Apache-2.0（见 [LICENSE](LICENSE)）。AJie 基于
> [MindReset/read_pico_firmware](https://github.com/MindReset/read_pico_firmware)（Apache-2.0）修改而来，
> 并使用了其他开源项目。所有来源与许可证都列在 **[THIRD_PARTY.md](THIRD_PARTY.md)** 和 [NOTICE](NOTICE) 里。

## 硬件

| | |
| --- | --- |
| 板卡 | 小纸 Pico / Read Pico（ESP32-S3，16 MB flash，8 MB Octal PSRAM） |
| 屏幕 | 4.7 寸 E0470A01，684×1216，16 灰阶墨水屏，驱动基于 [epdiy](https://github.com/vroland/epdiy) |
| 输入 | CST836U 两点触摸，屏下三个触摸键，电源键（经电源管理芯片） |
| 其他 | SC7A20H 加速度计、蜂鸣器、带 RTC 的 CW32L010 电源管理 MCU、TF 卡、Wi-Fi |

不支持其他开发板。

## 功能

**阅读**
- EPUB、TXT（UTF-8 / GBK）、CBZ、图片文件夹、扫描版 PDF；自动取封面并缓存。
- 排版：字体、字号、行距与段距、页边距、首行缩进、字距、两端对齐、避头尾、悬挂标点、TXT 自动排版、竖排、
  简繁转换。所有选项都可以**按书保存**。
- 阅读背景（白底 / 方格 / 图片边框）、EPUB 脚注弹窗、搜索、书签、划线与批注、查词与生词本、阅读计划、
  自动翻页、晃动翻页、触摸锁、转屏。
- 翻页方式：点击、滑动、三个触摸键、电源键（单击下一页，双击上一页），点击分区可自定义。翻页动画（水波纹、
  滑动、擦除、仿真卷页）可选，默认关闭。
- 两种刷新风格（清晰黑白 / 柔和灰阶）、定期清残影、全局夜间反色模式。
- 页脚提示：本章或全书剩余页数与时间。
- 进度同步：KOReader 同步服务器；微信读书书架与离线下载；OPDS 书库；WebDAV。

**书架与首页**
- 封面墙或列表、状态筛选、拼音搜索、多书架，可指定 TF 卡里的一个文件夹当书架。
- 首页：继续阅读卡、日期卡、可切换的小组件卡、阅读手帐（统计、月历、书摘）。
- 屏保：书籍封面、日期诗文、老黄历、日历页、方块拼贴、阅读小票、照片、透明图片。

**应用与工具**
- 学习：背单词（英语考试词书、JLPT）、闪卡、诗词、汉字笔顺、成语接龙、公式速查。
- 游戏：2048、俄罗斯方块、推箱子、华容道、扫雷、数独、五子棋、象棋、纸牌接龙、数织、24 点。
- 工具：计算器、单位与汇率换算、计时、秒表、番茄钟、节拍器、待办、便签、账本、习惯打卡、倒数日、
  带农历和节气的日历、天气、画板。
- Wi-Fi 传书网页、USB 读卡、Calibre 无线、备份与恢复。

**系统**
- 多用户、儿童模式、PIN 锁、方块风格内的主题、低电量策略。
- 双 OTA 分区与自动回滚、安全模式、崩溃报告、带更新说明的在线更新。
- 深睡后短按电源键即可唤醒；固件升级不会清掉 Wi-Fi、账号和阅读数据。

## 构建

需要 [ESP-IDF v6.1](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/get-started/index.html)。

```bash
. ~/esp/esp-idf-v6.1/export.sh
idf.py build
```

内置字体由完整的寒蝉端黑 VF（SIL OFL 1.1，体积大，没放进仓库）生成。`main/assets/builtin.ttf` 已经生成好；
只有改了界面文字才需要 `python3 tools/gen_builtin_font.py`，并把 VF 放到 `tools/fonts/ChillDuanSansVF.ttf`
（下载地址和 SHA-256 见 [sdcard/README.md](sdcard/README.md)）。

不接板子也能跑的主机测试和界面预览在 `tools/` 下（`tools/run_host_tests.sh`、`tools/ajie_preview/run.sh`）。

## 刷机

**网页安装（最省事）：** 用 Chrome 或 Edge，USB 连接后打开 <https://veradroid.wenjin.jp/ajie>。

**从源码 USB 刷机：** 用脚本，它会先校验资源镜像，再分五段写入：

```bash
tools/flash_ajie.sh [串口] [构建目录]
```

> **不要刷合并的整片镜像。** AJie 把设置、Wi-Fi、账号和阅读进度放在 NVS，内置书库有自己的分区。合并镜像会把
> `0x9000–0x10000` 填成 `0xFF`，等于清空 NVS。请始终分五段写：bootloader `0x0`、分区表 `0x8000`、程序
> `0x10000`、otadata `0xD10000`、资源镜像 `0xD20000`。

第一次刷之前，请先用 `esptool read-flash` 备份原固件，方便以后刷回去。

## 在线更新

刷好之后，设备每天最多检查一次更新清单（默认 `https://veradroid.wenjin.jp/static/ajie/update.json`，可改，留空表示不检查）。
有新版本时会显示更新说明，让你选择**立即更新**、**暂不更新**或**跳过此版本**。下载内容用 SHA-256 校验，写入另一个
OTA 分区，新固件起不来会自动回滚。详见 [docs/ONLINE-UPDATE.md](docs/ONLINE-UPDATE.md)。更新引导程序本身需要用网页安装或
USB 刷机。

## 目录

| 路径 | 内容 |
| --- | --- |
| `main/` | 固件主体：主循环、显示、界面库、图书引擎、各类应用 |
| `components/` | 板级支持、芯片驱动、epdiy 分支、波形表、微信读书客户端、资源分区 |
| `tools/` | 生成器（字体、图标、数据）、主机测试、预览、打包脚本 |
| `docs/` | 更新日志、显示与排版笔记、在线更新说明 |
| `web-install/` | 网页安装页（固件文件不放在仓库里） |
| `partitions_16M.csv` | 分区表（双 OTA、书库、资源、coredump、扩展 NVS） |

## 致谢

AJie 站在很多开源工作的肩上：MindReset 的 Read Pico 固件与驱动、epdiy、ESP-IDF、CrossMux（微信读书客户端、手写数字、
老黄历与成就逻辑）、stb、TJpgDec、寒蝉端黑 / 思源黑体 / Figtree 字体、OpenCC、pypinyin，以及 ECDICT、chinese-poetry、
chinese-xinhua、JMdict、hanzi-writer-data 等数据集。名称、许可证、链接和尚待确认的事项见 [THIRD_PARTY.md](THIRD_PARTY.md)。

自行修改屏幕波形可能让板卡失去保修，波形表不要手工编辑。

## 许可证

AJie 自己的代码以及它所基于的上游固件使用 Apache License 2.0；第三方部分保持各自的许可证（epdiy 分支为 LGPL-3.0，
另有 MIT、SIL OFL 1.1、公有领域等），见 [THIRD_PARTY.md](THIRD_PARTY.md)。
