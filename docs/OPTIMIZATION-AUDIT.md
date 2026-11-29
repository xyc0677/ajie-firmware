# AJie 系统优化体检（只读审计）

> 审计日期：2026-11-28。对象：`AJie` 固件（ESP32-S3 / 8 MB Octal PSRAM / 16 MB flash / 684×1216 16 级灰 epdiy / CST836U / CW32L010 PMU / TF / Wi-Fi）。
> 方法：只读源码 + `build/AJie.map`（19:17 那次编译，`esp_idf_size` / `nm` 统计）+ `sdkconfig`。没有改源码、没有刷机、没有碰串口。
> 注意：审计期间有多个子任务在并行改代码（例如 `ajie_assets` 分区、`ajie_alarm/todo/ha` 等新文件），个别行号可能已漂移，结论以结构性问题为主。
> 所有“收益”里的时间、电流数字凡未注明“实测”的都是**估算**，用来排序，落地前请按第 F 节的埋点实测。

---

## 0. 一页总览

| 指标 | 现状（证据） | 评价 |
| --- | --- | --- |
| 主循环 | 每 5 ms 轮询一次触摸 I2C（`main/app/app_loop.c:59,390,722`），PMU 事件每 200 ms 轮询一次（`app.h:151`） | CPU/I2C 永不空闲，是开 PM 的最大障碍 |
| 电源管理 | `CONFIG_PM_ENABLE` 未开、无 tickless idle；CPU 恒 240 MHz | 亮屏阅读时整机估 40–50 mA 底电流 |
| 刷新 | GC16 36 相 / GL16 37 相 / DU 20 相，帧周期 11.09 ms（≈400 / 410 / 222 ms）；跟随 DU 8 帧（≈90 ms） | 波形时间主导“触摸→上屏”，渲染其次 |
| 渲染 | `aj_fill → epd_fill_rect → epd_draw_hline → epd_draw_pixel` 逐像素 RMW（`ajie_ui.c:135`，`epdiy.c:41,76`）；字形逐像素（`ttf_font.c:2561`） | 竖屏下每像素一次旋转+边界检查，填满整屏估 100–170 ms |
| 内部 RAM 静态 | DIRAM 已用 177.5 KB（.bss 93 KB / .data 23 KB / IRAM 溢出 .text 61 KB）；IRAM 16 KB 100% | 有约 30 KB 静态 BSS 可直接挪 PSRAM |
| app 分区 | 镜像 3.81 MB / 4 MB（91%），其中 `builtin_ttf` 1.16 MB、`lock_4bpp_bin` 416 KB、`upload_html` 73 KB | 字体搬去 assets 分区的工作正在进行，做完约降到 2.6 MB |
| NVS | 分区仅 20 KB（`partitions_16M.csv`），每本书一条 24 B+路径 的进度 blob、统计 1 KB blob 每 60 s 写一次 | 书多后有写满风险；满了 `settings.c:50` 会整片擦除 |
| 崩溃取证 | 无 coredump（`MINIMAL_BUILD ON`，`CMakeLists.txt:6`），panic 直接重启，主循环未挂 TWDT | 现场崩溃几乎无法复盘 |
| OTA | `esp_ota_mark_app_valid_cancel_rollback()` 在首帧刚上屏就调用（`app_loop.c:386`） | 太早，晚崩的坏固件回不去 |
| 启动 | `epd_clear()` 3 轮×26 帧（`render.c:315`）+ GC16 开机图 + 2 次 DU + GC16 首页；软睡（默认电源键）醒来=整机重启并回首页 | 每次唤醒都要走完整开机，估 2.5–3.5 s 且回不到原页 |

**最推荐先做的 5 条**（详见第 G 节）：A1 分区预留、A3+A2 崩溃取证与 OTA 健康判定、A5 阅读器预排版竞态、A6 书库扫描缓存、A8 快速填充/绘制。

---

## A. 立即可做（高收益、低风险）

### A1. 趁 `assets` 分区还没发布，在 flash 尾部预留 coredump 与扩展 NVS 分区
- **现状证据**：`partitions_16M.csv` 新加的 `assets, data, 0x40, 0xD20000, 0x2E0000` 一直铺到 16 MB 末尾；`otadata` 结束于 0xD12000，0xD12000–0xD20000 只剩 56 KB 空洞。`nvs` 只有 0x5000（20 KB，4 页可用 ≈ 500 个条目）。内置字体 1.16 MB，assets 2.9 MB 至少空出 1.5 MB。
- **问题**：分区表一旦随正式版发布就很难再改（改动需要整片重写、迁移用户数据，按升级兼容要求代价很高）。现在不留，以后 coredump 和更大的 NVS 都没地方放。
- **建议改法**：把 `assets` 缩到 0x2A0000（2.6 MB，仍是字体的 2 倍），尾部新增：
  - `coredump, data, coredump, 0xFC0000, 0x10000`（64 KB）
  - `nvs_ext, data, nvs, 0xFD0000, 0x30000`（192 KB，书籍进度/统计/词书进度专用，`nvs_flash_init_partition("nvs_ext")`）
  - 前面所有分区偏移不动，与现有“用户数据不动”的承诺一致。
- **预期收益**：为 A2/A13 打地基；NVS 容量 ×10。
- **风险**：低（assets 尚未发布）。`mk_assets.py` 与 `ajie_assets.c` 里如有写死的分区大小要同步。
- **工作量**：0.5 天。

### A2. 打开 coredump 到 flash，开机后转存到 TF 并在“关于本机”显示
- **现状证据**：`CMakeLists.txt:6` `MINIMAL_BUILD ON`，`main_requires` 不含 `espcoredump`，`sdkconfig` 中没有任何 `ESP_COREDUMP_*` 项；`CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT=y`，`app_main.c:78` 只打印一次 reset reason。
- **问题**：用户手上的设备崩溃后只剩“又重启了”，USB 串口不接就没有任何线索。
- **建议改法**：`main_requires` 加 `espcoredump`；`CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y`、`CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF=y`、`CONFIG_ESP_COREDUMP_CHECKSUM_CRC32=y`、`CONFIG_ESP_COREDUMP_MAX_TASKS_NUM=24`。开机在 `app_main` 里 `esp_core_dump_image_check()`，有就用 `esp_core_dump_get_summary()` 取 PC/回溯写到 `/sdcard/.ajie/crash/YYYYMMDD-HHMM.txt`（完整 ELF dump 也可整段拷出），然后 `esp_core_dump_image_erase()`；传书网页加一个下载入口。再加一个 `RTC_NOINIT_ATTR` 的“上次在哪一页 / 最近 8 条关键日志”环形缓冲，panic 后仍可读（软件复位不清 RTC 慢速内存；EN 掉电会清，这点要知道）。
- **预期收益**：现场崩溃可复盘，`idf.py coredump-info` 直接给回溯。
- **风险**：低。coredump 写 flash 发生在 panic 里，与 PSRAM 无关；分区要 A1 先留好。
- **工作量**：1 天。

### A3. OTA 健康判定延后 + 连续崩溃计数 + 安全模式
- **现状证据**：`app_loop.c:383-386` 首帧 `app_present(..., APP_REDRAW_FULL)` 之后立即 `esp_ota_mark_app_valid_cancel_rollback()`；`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`。
- **问题**：只证明“首页能画出来”。进阅读器崩、联网崩、锁屏回来崩的坏固件都会被确认为有效，回滚形同虚设。
- **建议改法**：
  1. 主循环里记一个 `s_boot_ms`，满足“运行 ≥ 60 s 且至少处理过 1 次用户输入（或进入过一次锁屏并成功唤醒）且内部 RAM 最小空闲 > 40 KB”才调用确认；在确认前如果 panic，bootloader 自然回滚。
  2. NVS（或 A1 的 `nvs_ext`）存 `boot_fail`：`app_main` 开头 +1，A3.1 的确认点清零；`esp_reset_reason()` 为 PANIC/TASK_WDT/INT_WDT 时计入。连续 3 次 → 安全模式：强制内置字体、不自动联网、不恢复上次页面、首页提示“检测到连续异常重启”，并给“清除阅读缓存 / 恢复默认设置”两个按钮。
- **预期收益**：OTA 真正可回滚；坏数据（损坏的字体文件、异常 EPUB）导致的启动循环可自救。
- **风险**：低。注意“确认前用户又刷了一次网页 OTA”的分支：`read_pico_transfer.c:1356` 已在判断 PENDING_VERIFY，逻辑要一致。
- **工作量**：1 天。

### A4. 主循环挂任务看门狗
- **现状证据**：全仓没有 `esp_task_wdt_add`；`CONFIG_ESP_TASK_WDT_PANIC` 未设，TWDT 只监视两个 IDLE 任务（`CHECK_IDLE_TASK_CPU0/1=y`，5 s）。主循环里大量 `portMAX_DELAY`（如 `app_book.c:246` `lock_draw()`、`:1250/:1400` 等待预排版）。
- **问题**：主循环若死锁在信号量上，IDLE 照样运行、TWDT 不会报，墨水屏又保留最后一帧——设备“看起来正常但没反应”，只能长按电源。
- **建议改法**：`app_loop_run` 开头 `esp_task_wdt_add(NULL)`，每轮 `esp_task_wdt_reset()`；把 `CONFIG_ESP_TASK_WDT_TIMEOUT_S` 提到 30，`CONFIG_ESP_TASK_WDT_PANIC=y`（配合 A2 留 dump）。会长时间同步执行的路径（打开大 EPUB、首屏排版、Wi-Fi 同步阻塞等待）在循环体里补 `esp_task_wdt_reset()`。
- **预期收益**：卡死自动重启并留下现场。
- **风险**：中低——漏了喂狗的长操作会被误杀，所以先以 `PANIC=n` 跑一周只记录日志，确认没有误报再开 panic。
- **工作量**：0.5 天 + 观察期。

### A5. 修阅读器后台预排版的释放竞态
- **现状证据**：`app_book.c:831-845` `prep_task` 持 `s_draw_lock` 调 `draw_reader(s_next_fb, …)`，会读 `s_text`、排版结果和插图槽；`free_book()`（`app_book.c:1502-1534`）里 `book_layout_free(); free(s_text); html_blocks_free(...)` **没有先 `lock_draw()`**；`book_on_exit`（`:2481`）直接 `vTaskDelete(s_prep_task)`，随后删除 `s_draw_lock`。`kick_prep()`（`:858-860`）是发通知不等待的。
- **问题**：翻页后立刻离页/回书架/锁屏下电时，预排版线程可能正在画下一页：`free_book` 会把它正在读的内存释放掉（use-after-free，随机崩溃或花屏）；`vTaskDelete` 可能删掉一个持锁的任务（锁永远不还，之后再 `vSemaphoreDelete` 是未定义行为）。这类问题偶发、难复现，正是“偶尔重启”的典型来源。
- **建议改法**：`free_book()` 开头 `lock_draw()`、结尾 `unlock_draw()`（`release_caches()` 已经是这么写的，`:1538`）；`book_on_exit` 删除任务前先 `lock_draw()` 确认它停在 `ulTaskNotifyTake`，或改为设置 `s_prep_quit` 标志 + `xTaskNotifyGive` + 等 `s_prep_done` 后让任务自己 `vTaskDelete(NULL)`。
- **预期收益**：消除一类随机崩溃。
- **风险**：低（注意 `lock_draw` 不可重入，`free_book` 的调用者里如已有持锁路径要改成内部版本）。
- **工作量**：0.5 天。

### A6. 书库扫描改成“有变化才扫” + 单次打开 NVS
- **现状证据**：`app_ajie_home.c:218-227` 每次 `home_enter` 都 `scan()` → `ajie_library_scan()`；书架 `app_ajie_shelf.c:153` 同样。扫描体 `ajie_library.c:194-215` 对**每本书**：`stat()`（FATFS 的 stat 要从目录头线性找这一项，n 本书就是 O(n²) 次目录项比较）+ `book_progress_load()`（`book_progress.c:94-113`，每本书一次 `nvs_open/nvs_get_blob/nvs_close`）+ `read_cache_head()`（每本书一次 `fopen` 封面缓存目录里的文件，又是一次目录查找）。TF 是 1 位 SDMMC（`read_pico_sd.c:100`）。
- **问题**：按中键回首页、从任何页面回首页都要等扫描完。50 本书估 0.2–0.5 s，200 本书估 1–3 s（1 位总线随机读几毫秒一次）。这是“回首页不跟手”的主要原因。
- **建议改法**：
  1. `ajie_library` 加 `generation`：传书完成（`file_changed_cb` 已经有 `book_progress_forget` 钩子）、文件页删除/改名、微信读书/同步下载完成、TF 插拔（`poll_media`）时 `ajie_library_invalidate()`；home/shelf 进页只在 dirty 时扫描，否则直接用内存里的列表（只重新排序“最近阅读”即可）。
  2. 扫描时改用 FatFs 原生 `f_opendir/f_readdir`（`FILINFO` 自带 `fsize`/`fdate`/`fattrib`），省掉每本书的 `stat()`；或者至少用 `readdir` 的 `d_type` 判普通文件，大小留到真正需要（详情页）时再取。
  3. `book_progress_load` 增加批量接口：扫描前 `nvs_open` 一次、循环里 `nvs_get_blob`、最后关一次。
  4. 封面头信息合并成一个索引文件 `/sdcard/.ajie/covers/index.bin`（key→has_cover/title/author），扫描时一次读入，不再每本 `fopen`。
- **预期收益**：回首页从“等扫描”变成“立即重画”，书多时省 0.3–3 s（估）。
- **风险**：低；失效时机漏一处就会出现“新书不显示”，所以保留书架页的“下拉/长按刷新”手动入口兜底。
- **工作量**：1 天。

### A7. 锁屏/解锁/开机去掉三轮 `epd_clear()`
- **现状证据**：`render.c:314-332`：`epd_clear_area` = 3 轮 ×（10 帧压黑 + 13 帧擦白 + 3 帧收尾）= 78 次整屏推像素；调用点 `sleep.c:325`（锁屏画屏保前）、`sleep.c:352`（解锁后）、`app_main.c:98`（开机）、`display.c:194`（欠载兜底）。锁屏后紧接着 `epd_hl_update_screen_from_white(GC16)`，解锁后当前页再来一次整页刷新。注释里能看到厂商自己测过“3→1”。
- **问题**：每次锁屏、每次解锁都要额外 ~0.8–1 s（估：78 帧 × ~11 ms）和三次黑白大闪，再加一次 GC16。Kindle 的做法是直接一次 GC16（全波形本身就带擦除）。
- **建议改法**：
  - 锁屏：`back_fb` 就是屏上当前页的准确参考，直接 `epd_hl_update_screen_full(hl, MODE_GC16)` 画屏保，不 clear。
  - 解锁：屏上是屏保，`back_fb` 也是屏保，当前页用一次 GC16 全像素刷，不 clear、不 `set_all_white`。
  - 开机：见 B5；在 B5 之前可先把 `epd_clear_area` 的轮数降到 1（`epd_clear_area_cycles(area, 1, …)`，从 main 侧调用，不动 epdiy）。
  - 保留一个“每 N 次锁屏做一次完整 3 轮 clear”的计数器，防止长期 DC 不平衡/残影。
- **预期收益**：锁屏和解锁各快 0.8–1 s，少三次闪屏（估）。
- **风险**：低中，主要是残影观感，需要真机连续锁/解锁 30 次看灰底。
- **工作量**：0.5 天。

### A8. 快速填充与绘制原语（按物理行、按字节写 4bpp）
- **现状证据**：
  - `ajie_ui.c:135` `aj_fill` → `epd_fill_rect`（`epdiy.c:187`）→ 每行 `epd_draw_hline`（`epdiy.c:41`，逐像素）→ `epd_draw_pixel`（`epdiy.c:76`：每像素一次 `_rotate()` switch、两次边界判断、三次 `epd_width()/epd_height()` 函数调用、半字节 RMW）。epdiy 组件按全局 `-Os` 编译。
  - 竖屏（`AJ_W=684, AJ_H=1216`）下逻辑横线在内存里是纵向，跨物理行。
  - `aj_round_fill`（`:155`）每逻辑行一次 `sqrtf` + 1 像素高的 `aj_fill`；`aj_round_stroke` 同理；`aj_hatch`（`:199`）对每个像素都调一次 `aj_fill(1×1)` 还带取模；`aj_icon`（`:245`）每像素一次除法；`aj_blit_gray`（`:262`）每像素一次除法；字形 `blit_glyph`（`ttf_font.c:2561`）逐像素 `epd_draw_pixel`。
  - 调用量：`aj_fill(` 246 处、`aj_round_fill/stroke` 124 处、`aj_hatch(` 10 处。
  - 团队已经意识到这个问题：`ui_kit.c:1075-1095` 的 `ui_clear_rect_fast` 注释写明了原因，但只支持涂白。
- **问题**：估每像素 30–50 个周期，铺满一屏（83 万像素）≈ 100–170 ms；卡片多的页面（设置、统计、小组件）渲染估 30–100 ms，直接加在触摸→上屏的路径上，“流畅”模式的 DU 只有 ~220 ms，渲染占比很可观。
- **建议改法**（全部在 main/ 侧，不碰 epdiy）：
  1. 把 `ui_clear_rect_fast` 泛化为 `ui_fill_rect_fast(fb, rect, gray)`：旋转到物理矩形，按物理行 `memset` 中间整字节（`gray>>4` 复制到高低半字节），首尾奇数列单独处理半字节。`aj_fill` 改走它。
  2. `aj_round_fill`：中间“去掉四角”的部分用 1～3 个大矩形一次填，只有四角 radius×radius 区域逐行；`corner_inset` 结果按 radius 缓存成小表。
  3. `aj_hatch`：在物理坐标里每行算一次图样起点，按字节写（45° 斜纹在旋转后仍是 45°）。
  4. `aj_icon`/`aj_blit_gray`：`ink/bg` 组合的 16 级混色表预先算好（16 B），去掉每像素除法；直接写物理地址。
  5. 字形：见 B3（缓存预旋转），短期先给 `blit_glyph` 做“裁剪一次 + 直接写物理地址”的内联版本。
  6. 用现成的 `tools/ajie_preview*` 主机预览做逐字节回归：新旧实现对同一页渲染结果必须完全相同（四种旋转都测）。
- **预期收益**：填充类 10–50 倍、图标/字形 2–4 倍（估）；整页 render 时间估减 50–80%。
- **风险**：低（有主机像素级对比兜底）；注意 `ui_fill_rect_fast` 的半字节边界不能像 `ui_clear_rect_fast` 那样“多清一列”，非白色时必须精确。
- **工作量**：1–2 天。

### A9. 一组低风险 sdkconfig（启动与文件 I/O）
| 配置 | 现状 | 建议 | 收益（估） | 风险 |
| --- | --- | --- | --- | --- |
| `CONFIG_FATFS_USE_FASTSEEK` | n | y（`FAST_SEEK_BUFFER_SIZE=64`） | TF 上的 TTF（`ttf_font.c:281,401` `lseek`）与 EPUB（`zip_reader.c:48` `fseek`）是只读随机访问，向后/远距离 seek 不再顺着 FAT 链走；大字体首屏缺字时间明显下降 | 低：IDF 明确只对只读打开的文件生效，写模式自动回退 |
| `CONFIG_SPIRAM_MEMTEST` | y | n | 每次开机/软睡唤醒省 8 MB 内存自检（估 0.1–0.4 s） | 低；可在“设备自检”页里保留手动 PSRAM 测试 |
| `CONFIG_BOOTLOADER_LOG_LEVEL` | INFO | WARN | 启动日志少打 | 极低 |
| `CONFIG_FATFS_VFS_FSTAT_BLKSIZE` | 0（stdio 缓冲 128 B） | 先不改，见 C 节 | — | 4 KB 缓冲在 `ALWAYSINTERNAL=16384` 下会落内部 RAM，要和 B8 一起做 |
- **工作量**：0.5 天（含一次开机时间对比）。

### A10. 静态大缓冲挪到 PSRAM（约 30 KB 内部 RAM）
- **现状证据**（`nm -S` / `esp_idf_size --files`，均在 0x3FCxxxxx 内部 DRAM）：

| 符号 | 大小 | 位置 | 访问特征 |
| --- | --- | --- | --- |
| `seqs` | 17 408 B | `e0470_waveform_trim.c:86`（函数内 `static`） | 只在开机裁剪波形时用一次 |
| `s_catalog` | 5 472 B | `ttf_font.c:589` | 字体列表，进字体页时用 |
| `s`（weread 状态） | 2 968 B | `weread.c:114` | 微信读书会话，非热点 |
| `s_ev` / `s_voice` | 1 536 / 960 B | `buzzer_score.c:174,187` | 乐谱事件；ISR 是否访问需确认 |
| `s_hits` | 1 440 B | `app_ajie_words.c:104` | 词书搜索结果 |
| `s_b` | 1 028 B | `ajie_stats.c:79` | 统计（会写 NVS，见下） |
| `s_b` | 930 B | `app_ajie_sokoban.c:328` | 推箱子棋盘 |
| `row` | 684 B | `app_ajie_album.c:73` | 相册解码行 |
| app_book.c 合计 | 4 619 B | `app_book.c` 各处 | 阅读器状态 |
- **问题**：内部 RAM 只剩 120–135 KB，Wi-Fi + TLS 同时起来时余量很紧（`ajie_kosync.c:485` 已经在按 24 KB 最大块做降级判断）。
- **建议改法**：
  - `seqs`：改为 `heap_caps_malloc(…, MALLOC_CAP_SPIRAM)` 临时申请，用完释放（最干净，不需要任何 Kconfig）。
  - 其余：开 `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y`，给上述非 ISR/非 DMA 的变量加 `EXT_RAM_BSS_ATTR`。**例外**：会在 flash 写期间（NVS/内部 FAT/OTA 关 cache 时）被 ISR 访问的、交给 DMA 的缓冲必须留在内部（`read_pico_buzzer.c:82-83` 的 `s_chunk/s_hw` 看名字像是给硬件的，先别动）。`ajie_stats.c` 的 `s_b` 只是写 NVS 的**数据源**，NVS 写之前会拷贝，放 PSRAM 没问题。
- **预期收益**：内部 RAM +25–30 KB（`seqs` 一项就 17 KB）。
- **风险**：低。
- **工作量**：0.5 天。

### A11. 后台联网会话不要起网页服务器、保留 Wi-Fi 省电
- **现状证据**：`ajie_session.c:27-31` 天气/同步/KOReader 等后台会话直接 `read_pico_transfer_start(&cfg)`，`cfg.no_http` 未设；`read_pico_transfer.c:1862` `if (!cfg->no_http) esp_wifi_set_ps(WIFI_PS_NONE);` 并启动 httpd。`ajie_session_begin` 在 8 处被调用。管理接口只校验 Host/Origin（`read_pico_transfer.c:893-906`），网页 OTA 在 `:1530`，没有密码/PIN/签名。
- **问题**：
  1. 功耗：每次拉天气都把 Wi-Fi 省电关掉（估 ~100 mA 量级 vs MIN_MODEM 平均 20–40 mA），并多一个 httpd 任务栈（内部 RAM）。
  2. 安全：只要设备在后台联网，同一局域网里任何人都能不经确认访问文件管理和**刷写固件**（Host 头可以伪造，Origin 校验只防浏览器 CSRF）。
- **建议改法**：`ajie_session_begin` 默认 `.no_http = true`；只有传书页、或用户在面板里明确打开“联网时开放网页管理”时才起 httpd。网页 OTA 增加“设备上弹窗确认”或开机随机 4 位 PIN（显示在传书页，网页首次操作需输入）。
- **预期收益**：后台同步耗电下降（估 30–60%），关掉一个无认证的局域网固件刷写入口。
- **风险**：低；“网页同时可用”是有意为之的话，改成开关即可。
- **工作量**：0.5 天（PIN/确认另加 1 天）。

### A12. 定时类刷新后立即断 HV 轨
- **现状证据**：`display.c:34` `RAILS_IDLE_TIMEOUT_MS 8000`，任何一次刷新（含首页每分钟时钟 `app_ajie_home.c:272-281`、待机页时钟）后 HV 轨保持 8 s。
- **问题**：一小时 60 次时钟刷新 → 每小时有 8 分钟轨道空挂（估 SY7636A 轨道 + VCOM 空载几 mA）。
- **建议改法**：`display.c` 增加 `display_rails_hint_idle()`：非用户输入触发的刷新（`on_tick` 返回的 AREA/PAGE）结束后把截止时间设为“现在 + 300 ms”；用户触摸/按键后的刷新维持 8 s。主循环里 `on_tick` 路径调用一次即可，不改页面。
- **预期收益**：待机页/首页挂机时轨道开机时长降 ~95%。
- **风险**：极低（下一次刷新多一次几十毫秒的上电，定时刷新对此不敏感）。
- **工作量**：0.2 天。

### A13. NVS 防满：监控 + 书籍进度 LRU + 迁到扩展分区
- **现状证据**：`book_progress.c:23-26` 每本书一个 blob（24 B 头 + 最长 288 B 路径，约 3–10 个 NVS 条目）+ 每次写都先提交 `seq`；从不淘汰，只有用户“清进度”才删。`ajie_stats.c:211` 两个 ~1 KB blob 每 60 s（`FLUSH_MS`）重写一次。约 20 个命名空间共用 20 KB。`settings.c:49-52` 初始化遇到 `ESP_ERR_NVS_NO_FREE_PAGES` 会 `nvs_flash_erase()` **整片擦掉**（Wi-Fi、微信读书登录、统计、所有设置一起没了）。
- **问题**：读过的书越多越接近写满；写满时 `nvs_set_*` 返回 `ESP_ERR_NVS_NOT_ENOUGH_SPACE`，进度/统计静默保存失败；极端情况下下次开机初始化失败触发整片擦除。
- **建议改法**：
  1. 开机 `nvs_get_stats()`，`free_entries` < 15% 时日志告警并在“关于本机”显示“存储设置空间”；
  2. `rp_books` 命名空间做 LRU：超过 150 本时按 `seq` 删最旧的进度记录（KOReader 也只保留 sidecar）；
  3. 有 A1 的 `nvs_ext` 后，把 `rp_books`、`ajstat`、`ajwords` 迁过去（读旧写新，一次性迁移），主 NVS 只留设置和凭据；
  4. `settings.c` 的整片擦除改成：先尝试只擦 `nvs_ext`，主 NVS 擦除前把 `rp_wifi`/`ajsync` 读出来，擦完写回。
- **预期收益**：消除“书读多了进度丢失 / 设置被清空”的长期隐患。
- **风险**：低中（迁移要按发布门禁做“从线上版本升级”测试）。
- **工作量**：1 天。

### A14. 先埋点：每次上屏打印 render / diff / draw 耗时
- **现状证据**：epdiy 高层已经在 `highlevel.c:285-292` 打 `diff/draw/buffer update`；阅读器 `app_book.c:1340-1344` 有完整的 turn/bin/du/visible 计时；但通用页面的 `app->render()`（`app_loop.c:142,147,158`）没有计时。
- **建议改法**：`app_present` 里在 `render` 前后取 `esp_timer_get_time()`，与 `hl_record_timing` 的数据一起放进一个 16 项环形统计（页面名、redraw 类型、render_ms、draw_ms）；“网络诊断/关于本机”页展示中位数和最大值。触摸按下时间戳也记下来，算“按下→上屏完成”。
- **预期收益**：B/C 节所有“需实测”的项目都靠它定优先级。
- **风险**：无。
- **工作量**：0.5 天。

---

## B. 中期（收益大，需要较多改动或跨模块）

### B1. 触摸中断驱动 + 主循环事件化（开 PM 的前提）
- **现状证据**：`read_pico_init.c:87` 已经把 `READ_PICO_TP_INT_GPIO=43` 交给驱动，`cst836u.c:276` 有 `cst836u_int_asserted()`，但主循环每 5 ms 无条件 `cst836u_read()`（15 字节 I2C 读，400 kHz 下约 0.5 ms）；PMU 事件每 200 ms 一次 64 字节帧轮询（`read_pico_pmu.c:387-402`）；同一条 I2C 总线还挂着 IOE 和加速度计。
- **问题**：空闲时每秒 200 次 I2C 事务 + 5 次 PMU 帧，CPU 永远在醒；也增加了与 PMU/加速度计的总线争用。
- **建议改法**：
  1. INT 下降沿 ISR → `xTaskNotifyFromISR(main)`；主循环把 `vTaskDelay(5)` 换成 `ulTaskNotifyTake(pdTRUE, timeout)`，`timeout` = min(各截止时间：settle、菜单 GL16 整理、rails、媒体 500 ms、页面声明的下次 tick、长按 500 ms)；
  2. 只在“INT 有效 或 上一轮仍在触摸”时读 I2C（CST836U 按住期间 INT 持续有效/周期脉冲，需实测其 INT 模式，必要时写寄存器切到“持续低电平”模式）；
  3. PMU 只在 IOE INT（GPIO41，现已用于唤醒）有效时 poll。
  4. `app_desc_t` 增加可选 `next_tick_ms`（页面告诉主循环下次什么时候需要 on_tick），未提供的页面保持现在的 5 ms 节奏，渐进迁移。
- **预期收益**：空闲 CPU 唤醒次数从 200/s 降到个位数；触摸响应最多快 5 ms；为 B2 打基础。
- **风险**：中。`app_loop.c` 文件头有 Frozen 约定（只产出手势、不解释含义——本改动不违背，但要在文件头写明“节拍由事件驱动”）；所有依赖“每 5 ms 一次 on_tick”的页面（游戏动画、计时器、木鱼）要逐一确认。
- **工作量**：2–3 天。

### B2. 打开 PM：DFS + 自动浅睡
- **现状证据**：`# CONFIG_PM_ENABLE is not set`；CPU 240 MHz 常驻；`sleep.c:52-58` 为了在无 PM 下让手动浅睡掉 CPU 电，专门调了 `sleep_cpu_configure(true)`。
- **建议改法**：`CONFIG_PM_ENABLE=y`、`CONFIG_FREERTOS_USE_TICKLESS_IDLE=y`、`esp_pm_configure({max 240, min 80, light_sleep_enable = true})`；刷屏期间（`display.c` 的各 `update_display_*` 入口）持 `ESP_PM_CPU_FREQ_MAX` + `ESP_PM_NO_LIGHT_SLEEP` 锁，SD 读写、PMU 帧收发、蜂鸣器乐谱期间持 `NO_LIGHT_SLEEP`。Wi-Fi 驱动自己会拿锁。
- **预期收益（估算）**：亮屏阅读的空闲底电流从 40–50 mA 降到 5–15 mA。按 2050 mAh、每 30 s 翻一页估：连续阅读时长从 ~40 h 提到 ~100–150 h（实际要看屏幕刷新功耗占比）。
- **风险**：中高——Octal PSRAM 120 MHz 且关闭了温度调优（`sdkconfig.defaults` 注释），浅睡进出 MSPI 要重新稳定；USB-Serial-JTAG 控制台在浅睡时会断；GPIO43 中断要配置成可唤醒（`gpio_wakeup_enable`）。必须先做 B1，再在真机上做 24 h 稳定性 + 温度测试。
- **工作量**：3–5 天（含测量）。

### B3. 字形缓存预旋转 + 4bpp 打包，按物理行贴字
- **现状证据**：`ttf_font.c:2561-2577` 每像素 `epd_draw_pixel`，灰度字每像素还做一次 `mix_ink`（含除法）；缓存是 8 bit alpha（阅读槽上限 1.5 MB，`ttf_font.c:1967`）。
- **建议改法**：缓存插入时按当前旋转把位图转成物理方向并量化成 4 bit（16 级屏本来就只有 16 级），贴字时外层循环走物理行、内层连续字节，`fg/bg` 混色表 16 项预算好；裁剪在进入循环前一次算好。旋转改变时清缓存（`cache_reset` 已有）。
- **预期收益**：文字绘制估 2–4 倍；缓存容量相当于翻倍（同样 1.5 MB 能存 2 倍字形）。阅读器向前翻页已有预排版遮住，主要受益的是：开章首页、向后翻页、所有 UI 页面、屏保诗文。
- **风险**：中；有 `book_layout_host_test` / 预览工具可做像素对比。
- **工作量**：2 天。

### B4. 阅读器同时预排版“上一页”
- **现状证据**：`app_book.c:846-860` 只预排 `s_page + 1`；向后翻时 `app_book.c:1250` `if (dir < 0 && kick_prep()) xSemaphoreTake(s_prep_done, portMAX_DELAY);` 现排现等。
- **建议改法**：再加一个 PSRAM 帧缓冲（415 KB，8 MB PSRAM 足够）存 `s_page - 1`；向前翻后，旧当前帧直接变成“上一页缓存”（零成本 memcpy/指针交换），向后翻同理，只有跳转才失效。
- **预期收益**：向后翻页与向前翻页一样“即时出页”，省一次整页排版+绘制（估 50–200 ms，看字号与插图）。
- **风险**：低；`release_caches()` 里同步释放。
- **工作量**：1 天。

### B5. 软睡唤醒直达原页面，跳过开机图和三轮 clear
- **现状证据**：默认电源键=“深睡”=PMU 软睡，EN 拉低（`sleep.c:290-306`），醒来是整机复位；`app_main.c:96-121` 每次都 `epd_clear()` + 开机图 GC16 + 两次 DU 进度 + `app_loop.c:383` 首页 GC16；`first_app` 永远是首页（`app_main.c:133`）。
- **问题**：用户短按唤醒，要看两轮闪屏和开机动画（估 2.5–3.5 s），而且回到的是首页而不是刚才在读的书。Kindle/KOReader 都是“醒来即原页”。
- **建议改法**：
  1. 进软睡前在 NVS 写 `resume = {page_id, book_path, chapter, byte_off, t}`，并记下“屏上现在是哪张屏保”（屏保编号 + 参数足以在醒来后重画出同一帧）；
  2. 开机时若 PMU 报告是从 SOFT_SLEEP 唤醒（或 `resume.t` 在 24 h 内），跳过 `epd_clear`/开机图：先把屏保帧画进 `back_fb`（不上屏）作为参考，再直接用一次 GC16 画目标页（阅读器走 `app_book_open_direct`，`app_book.c:2923` 已经有）；
  3. 冷启动（真正上电/关机后开机）仍走现有开机图。
- **预期收益**：唤醒到可读估从 2.5–3.5 s 降到 1–1.5 s，并回到原页，少三次闪屏。
- **风险**：中——参考帧重建不准会留残影，所以第 2 步可以先保守地用“1 轮 clear + GC16”，验证后再去掉 clear。
- **工作量**：1–2 天。

### B6. 任务栈按需放 PSRAM，主任务栈瘦身
- **现状证据**（全部用 `xTaskCreate*`，栈在内部 RAM）：

| 任务 | 栈 | 文件 |
| --- | --- | --- |
| `weread` | 16 KB | `app_ajie_weread.c:593` |
| `book_prep` | 12 KB（创建后常驻到离开阅读器） | `app_book.c:851` |
| `fontdl` / `wordsdl` / `ajie_sync` | 各 10 KB | `app_ajie_fontstore.c:349` / `app_ajie_words.c:1044` / `app_ajie_sync.c:571` |
| `kosync` / `ajie_wx` / `aj_diag` | 各 8 KB | `ajie_kosync.c:458` / `ajie_weather.c:190` / `app_ajie_netdiag.c:167` |
| `bz_job` | 6 KB | `read_pico_buzzer.c:741` |
| `sd_probe` | 4 KB | `read_pico_sd.c:197` |
| 主任务 | 16 KB（`CONFIG_ESP_MAIN_TASK_STACK_SIZE`，为 PNG 解码局部变量加大） | `sdkconfig.defaults` |
- **建议改法**：`CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY=y` 与 `FREERTOS_TASK_CREATE_ALLOW_EXT_MEM=y` 已经开着，只差调用方：对**自身不做 flash 写**（不写 NVS、不写内部 FAT、不做 OTA）的任务改用 `xTaskCreatePinnedToCoreWithCaps(..., MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)`：`book_prep` 是首选（纯渲染）；网络下载任务若只写 TF 卡也可以（SDMMC 不关 cache），把“保存凭据/进度到 NVS”通过队列交回主循环做。主任务栈：把 PNG 解码的大局部数组改成堆上 PSRAM 申请，测 `uxTaskGetStackHighWaterMark` 后降到 8 KB。
- **预期收益**：阅读时 +12 KB 内部 RAM；同步/下载时峰值 +10–16 KB；主栈 -8 KB。
- **风险**：中——PSRAM 栈任务一旦调用了 flash 写会触发断言，必须逐个审计调用链（`esp_task_stack_is_sane_cache_disabled` 会在开发期报出来）。
- **工作量**：1 天。

### B7. 降低 `SPIRAM_MALLOC_ALWAYSINTERNAL`
- **现状证据**：`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384`、`RESERVE_INTERNAL=32768`：所有 ≤16 KB 的普通 `malloc` 先走内部 RAM——cJSON 节点、HTTP 头/URL 缓冲、FATFS LFN 工作区（`FATFS_LFN_HEAP`）、stdio FILE 缓冲、html 解析的小块都在抢内部 RAM。
- **建议改法**：降到 4096（或 2048）；对确实需要内部/DMA 的小缓冲显式 `MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA`（I2C、SD 驱动内部已经自己处理）。
- **预期收益**：联网 + 阅读并发时内部 RAM 峰值余量估 +10–30 KB，碎片化显著减少（大量小块不再插在内部堆里）。
- **风险**：中——小块频繁分配落到 PSRAM 会稍慢；需要配合 A14 的耗时埋点和 `heap_caps_get_largest_free_block(INTERNAL)` 对比。
- **工作量**：0.5 天 + 测量。

### B8. IRAM 瘦身
- **现状证据**：IRAM 16 384 B **100%**，溢出的 IRAM 代码在 DIRAM 占 61 KB；`CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH` 未开（libheap 4.3 KB 在 IRAM），`CONFIG_LOG_IN_IRAM=y`，GDMA/RMT/I2C/GPTimer 的 ISR 均在 IRAM。
- **建议改法**：开 `HEAP_PLACE_FUNCTION_INTO_FLASH`（不在 ISR 里 malloc 即可）；逐项确认哪些 ISR 真需要 cache 关闭时运行（只有在 flash 写期间也必须响应的才需要，例如 epdiy 刷屏 GDMA——刷屏和 NVS 写本就不该并发）。
- **预期收益**：内部 RAM +4–10 KB（估）。
- **风险**：中，每项都要跑一次“刷屏同时写 NVS / 传书写内部 FAT”的压力测试。
- **工作量**：1 天。

### B9. 后台网络任务合并成“网络窗口”
- **现状证据**：天气（`ajie_weather.c:190`）、KOReader（`ajie_kosync.c:458`）、同步、RSS/HA（并行开发中）各自 `ajie_session_begin/end`，每次都是完整的 `esp_wifi_init → start → 连接 → DHCP → … → deinit`（`read_pico_transfer.c:1826-1862`）。
- **建议改法**：做一个小调度器：各模块登记“下次需要联网的时间”，主循环在解锁后/用户空闲时开一次会话，把到期的任务排队跑完再统一断开；失败退避（1、5、30 分钟）。
- **预期收益**：联网次数和连接开销（每次估 1–3 s、峰值 100+ mA）成倍减少。
- **风险**：低中。
- **工作量**：2 天。

### B10. 首页封面准备挪出主循环
- **现状证据**：`app_ajie_home.c:262-270` 在 `home_tick` 里同步 `ajie_cover_prepare()`（`ajie_library.c:272-312`：从 EPUB 解压封面、JPEG/PNG 解码、缩放、写 TF），每个 tick 做一本。
- **问题**：每张封面估 100–500 ms，期间触摸不响应（主循环被占住）。
- **建议改法**：交给一个低优先级 PSRAM 栈工作任务，完成后置标志，主循环 `on_tick` 只负责 `APP_REDRAW_AREA` 刷那一格；或者至少在 `ctx->touch->touched`/最近 1 s 有输入时不做。
- **预期收益**：首次进首页/新书入库后的卡顿消失。
- **风险**：低（SD 访问要与阅读器的预排版互斥，复用现有锁）。
- **工作量**：1 天。

### B11. （框架项目）epdiy 局部刷新跳行
- **现状证据**：`highlevel.c:229-233` 差分算完后把 `diff_area` 改回全屏交给 `epd_draw_base`，每一帧都扫描全部 1216 行，局部刷新与整屏刷新帧时长相同（11.09 ms/帧，`docs/ONBOARDING.md` §6.4）。
- **建议**：在“framework-source 项目”里研究 gate 驱动快速跳过非脏行（部分 epdiy 分支与 Inkplate 驱动有类似做法），局部 DU 有望从 ~220 ms 降到 ~100 ms 量级。按约定，`components/epdiy/**` 属冻结区，**不进普通发布**。
- **工作量**：1–2 周（研究性质）。

---

## C. 需要真机测量后再定

| # | 项目 | 现状证据 | 想法与预期 | 风险/注意 |
| --- | --- | --- | --- | --- |
| C1 | flash DIO → QIO | `CONFIG_ESPTOOLPY_FLASHMODE_DIO=y`（120 MHz + HPM） | 内置字体改为从 assets 分区 mmap 后，冷字形光栅化直接读 flash；QIO 让 flash 带宽翻倍，代码 cache miss 也更快 | ZB25VQ128（厂商 0x5E）的 QE 位是否被 bootloader 正确设置要实测；失败会起不来，准备好 USB 恢复 |
| C2 | 数据 cache 64 KB → 32 KB | `CONFIG_ESP32S3_DATA_CACHE_64KB=y`（为渲染流式读 framebuffer） | S3 的 cache 占内部 SRAM，改 32 KB 可还 32 KB 内部 RAM | 要量欠载（`EPD_DRAW_EMPTY_LINE_QUEUE`）次数和刷屏时间；指令 cache 16→32 KB 则相反（花 16 KB 换代码速度），两者一起评估 |
| C3 | Wi-Fi 静态缓冲 16/16 → 10/10 | `ESP_WIFI_STATIC_RX_BUFFER_NUM=16`、`STATIC_TX_BUFFER=y`、`STATIC_TX_BUFFER_NUM=16` | 每个约 1.6 KB，联网期间可还约 19 KB 内部 RAM | 先用 `heap_caps_get_free_size(INTERNAL)` 在 `esp_wifi_init` 前后实测这些缓冲是否真在内部；再量传书吞吐（CHANGELOG 0.7.0 的提速依赖窗口和缓冲） |
| C4 | 低温波形 | 所有波形只有一个 0–50 ℃ 区间（`e0470_epaper_waveform.c:26-27`），`display.c` 全部传固定温度 25 | 冬天 5–10 ℃ 下墨粒变慢，残影/灰阶偏浅；SY7636A 有温度寄存器（`sy7636a.c:27,372`）可读 | 波形表禁改；可选的手段只有低温下改用 `E0470_FULL_WAVEFORM`（未裁剪 48 相）或降 pclk，需冷箱实测 |
| C5 | 日志开销 | `LOG_DEFAULT_LEVEL_INFO`；epdiy 每次刷新打 `diff/draw/...`，主循环每次切页打堆信息 | 发布版默认 WARN，诊断页可临时调到 INFO | 先测“USB 不接主机时 ESP_LOGI 的耗时”，若可忽略就不必动 |
| C6 | 跳过开机镜像校验 | `BOOTLOADER_SKIP_VALIDATE_ON_POWER_ON` 未开 | 字体搬出后镜像约 2.6 MB，校验估 100–150 ms | 失去损坏检测；与回滚配合时要谨慎，收益小，可最后考虑 |
| C7 | HV 轨保持时间 | 8 s（`display.c:34`） | 测“轨道常开静态电流”和“上电+VCOM 稳定时间”，决定 3–5 s 或按场景自适应（A12 已覆盖定时刷新） | 上电太频繁会增加首帧延迟 |
| C8 | NVS 磨损 | `ajstat` 两个 ~1 KB blob 每 60 s 写、书进度每 8 页写（`app_book.c:2109`） | 20 KB NVS 估每天写 1–2 MB，按 5 个扇区 × 10 万次估寿命数年，但叠加 A13 的容量问题；可改为“锁屏/离页/每 10 分钟”刷统计 | 用 `nvs_get_stats` 和擦除计数实测；迁到 A1 的 `nvs_ext` 后寿命 ×10 |
| C9 | PSRAM 120 MHz 无温补 | `sdkconfig.defaults` 注释写明温漂 20 ℃ 可能随机出错 | 加运行时监测：欠载次数、崩溃计数（A3）、启动时快速 PSRAM 抽检（替代 A9 去掉的整片 memtest），把结果上报到诊断页 | `SPIRAM_ECC_ENABLE` 会损失容量和速度，只在确有错误时考虑 |
| C10 | 主循环 render 真实占比 | 见 A8/A14 | 以 A14 的数据决定 A8/B3 的投入顺序 | — |

---

## D. 代码结构、可维护性与测试

### D1. 页面注册表一处定义
- **现状证据**：`app_registry.c` 的 `s_apps[]`（菜单顺序）和 `app_ajie_apps.c:48-64` 的宫格表（图标 + 名字 + 指针）是两份清单；新页面要改两处，还要改 `main/CMakeLists.txt`。页面已 55 个文件，还在快速增加。
- **建议**：一张 `app_entry_t { desc, icon, label, category, flags(hidden/kid_safe/needs_net/needs_sd) }` 表（X-macro 或 `.inc` 文件），菜单、宫格、设置里的“显示/隐藏应用”、儿童模式（已规划）都从它派生；`CMakeLists.txt` 用 `file(GLOB apps/app_*.c)`。

### D2. 抽公共组件
| 重复点 | 证据 | 建议组件 |
| --- | --- | --- |
| 屏幕键盘 | 背单词假名键盘（`app_ajie_words.c:129-260,650`）、同步/传书的文本输入（`app_ajie_sync.c`、`app_transfer.c`）、计算器键盘 | `ui_keyboard`：布局表（拼音/英文/数字/假名）+ 命中 + 按下态 DU + 光标；新增的便签、待办、HA、RSS 都要用 |
| 后台下载器 | `fontstore`/`wordsdl`/`ajie_sync`/`weread`/`kosync` 各自“建任务 + 进度 + 取消 + 结束清理”，栈 8–16 KB | `ajie_job`：统一的 PSRAM 栈工作任务池（1–2 个常驻 worker + 队列），进度/取消/错误码统一，正好落实 B6/B9 |
| 列表分页 | 设置、文件、书架、目录、书签、词书各自算每页行数/页码点 | `ui_list`：给数据源回调（count/draw_row/hit），自动分页、页码点、按下态 |
| 确认对话框/Toast | 书架删除、文件删除、清进度各自画按钮（`app_ajie_shelf.c:145` 等） | `ui_dialog` |

### D3. 测试与 CI 缺口
- **现状证据**：`tools/` 下已有 20+ 个主机测试（`run_book_host_tests.sh`、`ui_gesture_host_test.c`、`app_loop_host_test.c` 等）和 7 套页面预览；但 `.github/workflows/build.yml` 只做 `idf.py build` + `idf.py size`，**不跑任何主机测试**。
- **建议**：
  1. CI 加一个 `host-tests` job（ubuntu + gcc/clang，不需要 IDF 容器）依次跑 `tools/run_*.sh` 和 `python -m pytest tools/test_*.py`；
  2. 预览截图回归：`tools/ajie_preview*` 生成 PNG，与仓库里的基准图做像素比对（A8/B3 改绘制原语时必需）；
  3. 体积门禁：`idf.py size --format json` 解析，app 镜像 > 分区 85%、DIRAM .bss+.data 比基线增长 > 4 KB 时失败（防止再出现 `seqs` 这种 17 KB 静态数组悄悄进内部 RAM）；
  4. 新增测试建议：书库扫描与失效（A6）、NVS 满时的进度保存降级（A13）、预排版与 free_book 并发（A5，可用 pthread 主机桩）、锁屏/解锁刷新序列（A7，用 `display_host_stubs` 记录调用序列断言“没有 epd_clear”）、OTA 健康判定状态机（A3）。
- 清理：仓库根有 `build_assets/build_ext8/build_font2/build_fonts/build_net/build_net2/build_reader/build_saver/build_widgets/build_words` 等 10 个旧编译目录，建议统一放进 `.gitignore` 的 `build*/` 并定期删除。

---

## E. 新增功能建议（不在现有/已规划清单内）

按“这块硬件独有优势 × 用户价值 ÷ 成本”排序：

1. **USB 大容量存储传书（MSC）**：ESP32-S3 原生 USB OTG + TinyUSB MSC，插电脑直接出现一个盘（TF 卡），拖书即用、不需要 Wi-Fi。切换时 USB-Serial-JTAG 控制台会暂时不可用（同一组引脚），做成设置里的“USB 模式：调试 / 传书”。价值高，成本中（2–3 天）。
2. **Calibre 无线设备连接**（Smart Device App 协议，KOReader 同款）：Calibre 一键“发送到设备”、自动同步元数据和封面。已有 HTTP/TCP 栈与书库，成本中。
3. **蓝牙翻页器 / BLE 键盘**：BLE 5.0 已在硬件里；支持常见 Kindle 翻页遥控器（BLE HID 消费者键）和蓝牙键盘输入（配合便签/RSS 搜索）。注意 NimBLE 约需 40–60 KB 内部 RAM，必须在 A10/B6/B7 腾出空间之后，且与 Wi-Fi 共存要测。
4. **XTC/XTCH 预排版格式**（CrossPoint 生态）：在电脑/网页端把 PDF、复杂排版 EPUB 预渲染成页图包，设备端只做解压和贴图——这是 ESP32 上“看 PDF”的唯一现实路径，与已规划的 CBZ 共用图片管线。
5. **夜间反色 / 墨色深浅（gamma）调节**：16 级灰下给正文提供“加深墨色”（字形 alpha 曲线）和“黑底白字”两种模式，代价是改 B3 的混色表，几乎零内存。
6. **三键自定义映射**：左/中/右键、长按的功能可配（翻页、回首页、面板、刷新、截图、书签）。主循环已经集中路由按键，成本低。
7. **电量历史与续航预测**：PMU 已给 `soc_permille` 与充电状态；每 10 分钟记一点到 TF，画 7 天曲线、按最近耗电速率估“还能读几小时”，并能看出哪个功能耗电（配合 B2 验证节电效果）。
8. **节拍器**：蜂鸣器 + 大字 DU 闪拍，速度/拍号可调（与已规划的“乐谱”互补，成本很低）。
9. **长按查词（离线词典）**：复用背单词的 ECDICT 词库做阅读器内长按查词卡片（若“生词本”规划里已包含查词则合并）；StarDict 词典放 TF。
10. **手写涂鸦板 / 手写批注**：跟随 DU 波形（8 帧）已经用于笔迹，电容屏手指书写做速记，保存为 PNG 到 TF、可在网页下载；与“便签”合并成“文字/手写”两种便签。
11. **诊断与反馈页**：把 A2 的崩溃摘要、A14 的刷新耗时、A13 的 NVS 余量、欠载次数、内部 RAM 低水位集中展示，并一键导出到 TF/网页——对多人测试反馈非常省事。
12. **锁屏信息定时刷新（软睡下）**：借 PMU RTC 闹钟每 30/60 分钟唤醒、只刷屏保上的时间/电量/日程一角再睡（若已规划的“定时开关机/TRMNL 状态卡”覆盖此能力则合并实现）。

---

## F. 建议的测量方法（为 C 节和估算定量）

1. **耗时**：A14 的环形统计；阅读器已有 `reader time turn kindle …` 日志；开机用 `esp_log_timestamp()` 在 `app_main` 每一步打点（`read_pico_init`、`ttf_font_init`、首次 `update_display_*`、`UI ready`）。
2. **内存**：在 `switch_to()` 的现有日志（`app_loop.c:237-239`）基础上加 `heap_caps_get_minimum_free_size(INTERNAL)` 与各后台任务 `uxTaskGetStackHighWaterMark`；Wi-Fi 起/停前后各记一次。需要细分组件时用 `idf.py -B build_audit size-components` / `size-files`（本次用的是现有 `build/AJie.map` 离线分析）。
3. **电流**：USB 供电口串电流计或用 PMU 的电池电流读数（若协议支持），分场景记录：首页静置、阅读静置、翻页、Wi-Fi 同步、浅睡、软睡；B2 前后对比。
4. **刷新质量**：同一测试页连续 DU/GL16 30 次后拍照比对灰底；低温用冰箱 5 ℃ 放置 30 分钟后测。

---

## G. 前 15 条摘要（按收益/风险/工作量综合排序）

| 排名 | 编号 | 一句话 | 类别 | 工作量 |
| --- | --- | --- | --- | --- |
| 1 | A1 | assets 分区发布前在尾部留 coredump 64 KB + nvs_ext 192 KB | 稳定性/存储 | 0.5 d |
| 2 | A5 | 修阅读器预排版线程与 `free_book`/`vTaskDelete` 的竞态（use-after-free） | 稳定性 | 0.5 d |
| 3 | A3 | OTA 确认推迟到“运行 60 s + 有输入”，加连续崩溃计数和安全模式 | 稳定性 | 1 d |
| 4 | A2 | 开 coredump，开机转存 TF，关于页可看 | 稳定性 | 1 d |
| 5 | A6 | 书库只在有变化时扫描，扫描去掉逐本 stat/NVS/fopen | 响应速度 | 1 d |
| 6 | A8 | 填充/圆角/斜纹/图标/字形改为按物理行按字节写 | 响应速度 | 1–2 d |
| 7 | A7 | 锁屏/解锁不再三轮 `epd_clear`，改一次 GC16 | 响应速度 | 0.5 d |
| 8 | A11 | 后台联网不开网页服务、不关 Wi-Fi 省电；网页 OTA 加设备确认 | 功耗/安全 | 0.5–1.5 d |
| 9 | A10 | 17 KB `seqs` 等静态缓冲挪 PSRAM，内部 RAM +25–30 KB | 内存 | 0.5 d |
| 10 | A13 | NVS 余量监控、书籍进度 LRU、迁到 nvs_ext、避免整片擦除 | 稳定性/存储 | 1 d |
| 11 | B5 | 软睡唤醒直达原页面，跳过开机图 | 启动/体验 | 1–2 d |
| 12 | A14 | 每次上屏记录 render/draw 耗时，诊断页展示 | 可测量性 | 0.5 d |
| 13 | B1 | 触摸 INT 中断驱动、主循环按截止时间等待 | 响应/功耗 | 2–3 d |
| 14 | B2 | 开 PM（DFS + 自动浅睡），估阅读续航 2–3 倍 | 功耗 | 3–5 d |
| 15 | A9 + A12 | FATFS fast seek、关开机 PSRAM 全检；定时刷新后立即断 HV 轨 | 启动/I/O/功耗 | 0.7 d |

**最推荐先做的 5 条**：
1. **A1 分区预留**——有时间窗口，assets 一旦发布就改不动了。
2. **A5 预排版竞态**——确定性的内存安全 bug，改动小。
3. **A3 + A2 OTA 健康判定 + coredump**——让以后所有问题都“可回滚、可复盘”，是后续一切优化的安全网。
4. **A6 书库扫描缓存**——用户每天按几十次中键回首页，收益最直观。
5. **A8 快速绘制原语**（配合 A14 先量一下）——所有页面都受益，有主机预览做像素级回归，风险可控。
