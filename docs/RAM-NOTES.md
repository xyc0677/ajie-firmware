# 内部 RAM 与开书耗时笔记 / Internal RAM and open-time notes

状态：2026-11-29。这一轮板子在深睡、不在 USB 上，**没有任何真机数字**；下面只写“读码、读构建产物得到的事实”和“待真机验证的方案”，明确区分。
Status: the board was asleep and off USB this round, so there are **no on-device numbers**. This page separates facts read from code and
build output from plans that still need the device.

## 1. 已量到的（构建产物，事实）

`xtensa-esp32s3-elf-size -A build/AJie.elf`（0.13.0 构建）：

| 段 | 大小 | 说明 |
|---|---|---|
| `.iram0.text` | 76.8 KB | 放在内部 IRAM 的代码（中断、显示热路径、`-O2` 热点等） |
| `.dram0.data` | 29.8 KB | 已初始化全局数据 |
| `.dram0.bss` | 107.0 KB | 未初始化全局数据（成百上千个小对象，单个最大的只有 4 KB：`port_IntStack`、`_mscd_epbuf`、`g_cnxMgr`、三张 e0470 波形 LUT 各 3 KB） |
| `.dram0.dummy` | 61.7 KB | 链接保留区（ROM 占用） |

结论：静态数据里**没有单个大块可以挪走**；开机时堆约 199 KB + 21 KB（启动日志 `heap_init`），运行起来后空闲约 100 KB、最大块约 55 KB，
差额约 110 KB 是**运行期动态占用**（任务栈、驱动缓冲、Wi-Fi / lwip / TLS）。要知道具体是谁，需要真机上的 `heap_caps_dump`（见 §3）。

## 2. 各个杠杆的评估（读码 + ESP-IDF 文档，**未验证**）

| 杠杆 | 当前值 | 预期收益 | 风险 / 判断 |
|---|---|---|---|
| `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` | 16384 | 4~16 KB 的中等块不再先占内部 RAM，碎片更少 | 误当热路径缓冲的块会略慢；需要 DMA 却没带能力标记的代码会出错。**放进实验叠加配置（4096）待真机** |
| `CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM` | 16 | Wi-Fi 开着时省约 10 KB（降到默认 10） | 传书吞吐可能略降。**放进实验叠加配置待真机** |
| 按需任务栈放 PSRAM（`xTaskCreate…WithCaps`） | 内部 | 各 6~16 KB，Wi-Fi 联网任务同时跑时最明显 | **不做**：这些任务（天气、同步、订阅、更新）都会写 NVS 或 flash；PSRAM 栈的任务做 flash 操作会在缓存关闭时访问不到自己的栈 |
| `CONFIG_ESP_MAIN_TASK_STACK_SIZE` | 16384 | 降到 12 KB 省 4 KB | 上一轮量到空闲时只用 5.3 KB，但 EPUB 解压和 NVS 写入的峰值没量过。**不做**，先看 `heapdiag` 的 main 栈余量再定 |
| `book_prep` 任务栈 | 8 KB（上一轮已从 12 KB 降） | 已做 | — |
| `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC` | y | 已经走 PSRAM | — |
| `CONFIG_LWIP_TCP_WND_DEFAULT` / `RECVMBOX_SIZE` | 32768 / 32 | 只在 TCP 活动时占用，不影响空闲基线 | 动它会影响传书速度，不做 |
| epdiy / LCD / SD / USB 缓冲 | 内部 DMA | — | 必须在内部 RAM，不动 |

## 3. 这一轮实际做的

1. **`main/ajie_heapdiag.c`**：开机约 30 s、150 s、300 s 各打一行内部 / PSRAM 余量和约 20 个已知任务的栈余量（日志标签 `heapdiag`）。
   只读、不分配。原来的要求是“只在 DEBUG 日志级别”，但工程的日志上限是 INFO（`CONFIG_LOG_MAXIMUM_LEVEL=3`），`ESP_LOGD` 会被编译掉，
   所以用 INFO、只打三次；想关掉就编译时 `-DAJIE_HEAPDIAG=0`。
2. **`tools/ram_report.py`**：汇总上面的日志，还吃 `reader heap` 与 `page ->` 两种已有的堆日志。
3. **`tools/ram_experiment.sh`** 与 **`sdkconfig.ram-lean`**：真机 A/B（基线 vs 精简）。叠加配置已用 `idf.py -B build_ram` 编译通过（`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096`、
   `CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=10` 已生效）。板子醒着时：
   ```bash
   tools/ram_experiment.sh baseline   # 用当前 build/ 刷机，录 330 s，汇总
   tools/ram_experiment.sh lean       # 叠加配置另编译、刷机、录 330 s、汇总
   ```
   录日志期间：开传书网页、打开一本书翻约 30 页、进微信读书页看一眼。对比两份汇总里的“内部 free / 最大块 / 历史最低”和各任务栈余量，
   **稳定（无崩溃、无 TLS 失败、传书速度不降）且有收益**才把对应行并进 `sdkconfig.defaults`。

## 4. 开书耗时

已有的分段日志（`reader time open hint / source / epub index / progress / save,title,bookmarks,stats+sync`）之外，补了：

- **汇总行** `reader time open summary kind=.. chapters=.. pages=.. source=.. gloss=.. layout=.. meta=.. total=.. ms`：
  `source` 解析 / 建索引，`gloss` 词书，`layout` 首章解码 + 排版 + 首屏，`meta` 存进度 / 标题 / 书签 / 统计，`total` 点书到可以画首页。
  `tools/open_time_report.py` 按格式（`kind`）取中位数汇总。
- **MOBI 章节表缓存**：MOBI 第一次打开要把全书文本记录逐条解压，才能找到章节边界（`mobi_scan`），以前每次打开都重做。现在新增
  `main/book/book_open_cache.c/.h`（通用的开书索引缓存），MOBI 把“累计字节表 + 章节表”存到 TF 卡 `/sdcard/.ajie/cache/open/<路径哈希>-<标记>.idx`，
  第二次打开直接读：文件头记书的大小和修改时间，书变了、标记变了、校验不符都当没有缓存并重建；写失败不影响打开；只缓存 `/sdcard` 下的书。
  主机测试 `tools/run_book_open_cache_host_test.sh`：命中、书变了作废、只改修改时间作废、标记变了作废、载荷被破坏作废、`forget`、路径在根目录之外不缓存，全部通过。
  **预期收益**：典型 1.5 MB 的 MOBI 第二次开书省去整本解压，约 0.1~0.3 s（估算，没量过）。
  **没做**：删书时清缓存（接口 `book_open_cache_forget` 已有，没接到 `ajie_library_delete`，缓存文件很小，孤儿文件无害）；
  FB2 / DOCX / HTML 没有同类的整本扫描，EPUB 本来就有自己的索引缓存（日志里 `epub index=hit/miss`）。
- **没做的优化**：把封面、目录、元数据读取推迟到首页出现之后。没有真机分段数字之前，不知道哪一段是主要热点；
  而且首屏会用到书签（页上书签标）和划线（划线下划线），不能盲目后移。先用 `open_time_report.py` 看数字。

## 5. 待真机验证清单

- [ ] 刷机后开机 30 s / 150 s / 300 s 的 `heapdiag` 日志，`tools/ram_report.py` 汇总（基线）。
- [ ] `tools/ram_experiment.sh lean`，与基线对比；稳定且有收益再并入默认配置。
- [ ] 各格式（TXT / EPUB / MOBI / FB2）各开两次，`tools/open_time_report.py`；MOBI 第二次的 `source` 应明显小于第一次。
