# 版本变更 / Changelog

按日期和作者简述对用户可见的功能变化；详细实现历史见 Git。使用方法见 [README](../README.zh-CN.md)。
User-visible changes by date and author; Git retains implementation history. See [README](../README.md) for usage.

## 2026-11-30 · ajie · AJie 0.14.6

- 触摸：修复输入 Wi‑Fi 密码等场景一次点按打出两个字符的问题（“刷屏时补发点按”不再把触发刷屏的那一下当成新点按补发）。
  Touch: fixes one tap typing two characters (e.g. in the Wi‑Fi password page); the replay-tap-during-refresh option no longer replays the very press that started the refresh.

## 2026-11-30 · ajie · AJie 0.14.5

- 传书网页：屏保图片上传时可以缩小到“完整显示”（留白边）也可以放大，新增“完整显示”和“铺满”两个按钮，比例差很多的图默认完整显示；删除屏保图片不再整页重新加载，点击后立即消失，删得快。
  Transfer page: the screensaver upload editor can zoom out to show the whole picture (with margins) as well as zoom in, with Fit and Fill buttons, and pictures of a very different shape start fitted; deleting a screensaver picture no longer reloads the whole gallery, the tile disappears at once.

## 2026-11-30 · ajie · AJie 0.14.4

- 按键：电源键双击的判定间隔收窄到 260 毫秒，连着翻页时不再误回上一页；设置 → 高级 → 阅读操作新增“电源键双击上一页”开关，关掉后双击只是连翻两页。
  Keys: the power-key double-click window is narrowed to 260 ms so quick consecutive page turns no longer jump back; Settings → Advanced → Reading controls gains a "Power key double-click = previous" switch, and with it off a double press is just two next-page turns.

## 2026-11-30 · ajie · AJie 0.14.3

- 屏保：图片比例和屏幕差太多时不再裁剪，改为完整显示（留白边），不会再把封面的书名和两侧文字切掉；休眠画屏保前先整屏刷一次白，避免上一页的字影透在壁纸底下。
  Screensaver: pictures whose shape differs a lot from the screen are shown whole (with margins) instead of being cropped, so a cover's title and side text are no longer cut off; a whole-screen white is pushed before the saver so the previous page no longer ghosts under the wallpaper.

## 2026-11-30 · ajie · AJie 0.14.2

- 屏保：“图片”屏保左下角的日期小签改为跟“图片锁屏样式”走，默认（铺满屏幕）整屏只有图片，不再显示日期。
  Screensaver: the date tile on the "Picture" saver now follows the picture-lock style; by default (Fill) the screen shows the picture alone and no date.

## 2026-11-30 · ajie · AJie 0.14.1

- 稳定：调试口回复改为在两次推屏之间取样，不再因遍历内存让显示驱动欠载（只影响接电脑做调试的场景）；新增开书欠载复现脚本与真机冒烟测试的等待放宽。
  Stability: the debug port now samples between panel pushes so it can no longer underrun the display driver (only when debugging over USB); an open-book underrun repro script and more tolerant smoke-test waits are added.
- 屏保：图片类屏保找不到图片时显示白屏加月亮徽标，不再退回显示日期的诗文页。
  Screensaver: picture savers with no usable picture show a blank page with a moon badge instead of falling back to the date-and-poem page.

## 2026-11-30 · ajie · AJie 0.14.0

- 输入：屏幕拼音输入法（设备名称、用户名、待办、书架搜索和新建分类等可输中文）。
  Input: an on-screen pinyin input method (Chinese in the device name, user names, to-dos, shelf search and new categories).
- 传书：文件名过长或含非法字符时自动整理而不是拒绝；失败时给出具体原因；一次传 zip 压缩包会自动解开入库；补上 PDF、CBZ 的上传；可选传完按书名改名。
  Transfer: over-long or illegal file names are tidied instead of rejected; failures show the real reason; a zip of books is unpacked on the device; PDF and CBZ uploads work; optional rename by title.
- 电量：充满显示 100% 并画满图标，数字不再来回跳；关于页显示电压和估算剩余使用时间；低电量（20% / 10% / 5%）逐级省电、提示和保存后关机。
  Battery: full shows 100% with a full icon, no more flicker between 99 and 100; the About page shows voltage and an estimated remaining time; low battery saves power in steps at 20% / 10% / 5%.
- 笔记：划线、书摘、批注、书签和生词按书导出成 Markdown（可选推到 WebDAV 或 Webhook）；没有封面的书自动生成封面。
  Notes: highlights, notes, bookmarks and vocabulary export to Markdown per book (optional WebDAV or webhook push); books without a cover get a generated one.
- 书架与统计：分类可排序、批量改分类、按作者和系列分组；每本书的近 30 天阅读曲线；年度阅读报告与年度读书目标。
  Shelf and stats: sortable categories, bulk move, grouping by author or series; a 30-day reading curve per book; an annual reading report and yearly goal.
- 设备名称：界面上的“AJie”可以改成自己的名字；图片锁屏样式新增“叠加仅日期”。
  Device name: the "AJie" on screen can be replaced with your own name; the picture-lock style gains a date-only overlay.
- 稳定：下载时避开屏幕推送以减少显示欠载；关闭会引起欠载的内存诊断输出。
  Stability: downloads wait out a panel push to avoid display underruns; the heap diagnostics that could cause one are off.

## 2026-11-30 · ajie · AJie 0.13.1

- 设备名称：界面上的“AJie”可以改成自己的设备名称（设置 → 常用 → 系统，或传书网页「设备 · 偏好」），设置名字卡、开机画面、关于页、屏保署名和网页标题都会跟着换；头像字母随名称自动生成。
  Device name: the "AJie" shown on screen can be replaced with your own device name (Settings, or the web page's Device · Preferences); the profile card, boot screen, About page, screensaver captions and web page title follow it.
- 屏保：图片锁屏样式新增“叠加仅日期”，不再显示休眠那一刻的时间。
  Screensaver: the picture-lock style gains "date-only overlay" so the frozen time of the moment it slept is no longer shown.
- 稳定：关闭会在屏幕推送期间引起显示驱动欠载的内存诊断输出；调试控制台回复改为等推送结束；新增真机冒烟测试。
  Stability: the heap diagnostics that could underrun the display driver during a push are off by default; the debug console replies after the push; an on-device smoke test is added.

## 2026-11-29 · ajie · AJie 0.13.0

- 格式：新增 MOBI / AZW / AZW3 / PRC（无 DRM）、FB2（含 .fb2.zip）、HTML、Markdown、RTF、DOCX 阅读；TXT 自动识别 UTF-16、Big5、Shift-JIS、EUC-JP。
  Formats: MOBI / AZW / AZW3 / PRC (no DRM), FB2 (incl. .fb2.zip), HTML, Markdown, RTF and DOCX; TXT detects UTF-16, Big5, Shift-JIS and EUC-JP.
- 阅读：取词支持成语和日语词、查词卡一键加入生词本并带出处页码；孤行寡行控制；多设备进度“最新位置赢”（询问 / 自动跳转 / 忽略）；书库读出系列与出版社并可按作者、系列筛选；后台预排版，翻页不再等排版。
  Reader: idiom and Japanese word lookup with one-tap vocabulary and page-numbered sources; widow/orphan control; "latest position wins" sync (ask / auto-jump / ignore); series and publisher metadata with author/series filters; background layout look-ahead so page turns no longer wait for layout.
- 显示：智能刷新（按变化量选快刷、灰阶或整屏）、静置整理（默认关）、灰阶条校准页。
  Display: smart refresh (chooses fast, gray or full refresh by how much changed), idle clean-up (off by default) and a gray-bar calibration page.
- 设置：分“常用”和“高级”两层，首页默认只留在读卡，新增“精简模式”；主存储快满时自动清理旧数据，设置不会因存满丢失；设置键加版本迁移。
  Settings: split into Common and Advanced, the home page defaults to the reading card only, a new Lean mode; the main NVS is cleaned automatically when nearly full so settings are never lost; versioned settings keys.
- 体验：首次开机引导、英文界面（语言可选）、界面大小（标准/大）。
  Experience: a first-run guide, an English UI (selectable) and a UI size option (standard/large).
- 格式：MOBI 的脚注与精确目录、老式压缩的 MOBI、DOCX 表格与图片、文字型 PDF（基础版）。
  Formats: MOBI footnotes and exact table of contents, old-style compressed MOBI, DOCX tables and pictures, text-based PDF (basic).
- 更新：更新清单可离线签名验签；国内网络下检查和下载自动换用镜像。
  Update: the update manifest can be signed and verified; the check and download fall back to mirrors on networks where the main site is slow.
- 发布：网页安装增加“检测线路”，浏览器里逐条试线路并自动选最快的。
  Installer: a line check that probes each download route in the browser and picks the fastest.

## 2026-11-29 · ajie · AJie 0.12.2

- 在线更新：国内网络也能更新——检查清单和下载固件失败时自动换用 jsDelivr 镜像；网页安装增加镜像入口。
  Online update: works from mainland China networks too: when the manifest or download fails it falls back to jsDelivr mirrors; the web installer gains mirror buttons.
- 按键：电源键翻页更跟手，一发现按下就先翻页，查询间隔缩短。
  Keys: power-key page turns react faster: the page turns as soon as the press is seen and polling is quicker.

## 2026-11-29 · ajie · AJie 0.12.1

- 传书网页：重做导航，手机端底部 5 个入口、电脑端左侧栏；新增首页仪表盘、新手任务清单与首次引导、功能搜索、书架批量管理与文件夹上传、在线更新页、透明叠图管理和帮助页。
  Transfer web page: new navigation (bottom bar on phones, sidebar on desktop), dashboard, onboarding checklist and first-run guide, search, bulk shelf management and folder upload, online update page, overlay manager and a help page.
- 可靠性：补发刷屏期间的点按（实验，设置里默认关）；扩展存储余量告警；电源键与锁屏相关的小修复。
  Reliability: replay taps made during a refresh (experimental, off by default); extra-NVS headroom warning; small power-key and lock fixes.
- 系统：开机画面更早出现，阅读预渲染任务内存占用更小。
  System: boot screen appears earlier; the reader prepare task uses less internal RAM.

## 2026-11-29 · ajie · AJie 0.12.0

- 阅读：电源键翻页（单击下一页、双击上一页）、点击分区自定义、EPUB 脚注弹窗、阅读背景（方格/图片边框）、页脚“本章剩余”提示。
  Reader: power-key page turns (click next, double-click previous), custom tap zones, EPUB footnote popups, reading backgrounds, "chapter remaining" footer hint.
- 排版：TXT 自动排版、两端对齐、避头尾、悬挂标点、字距与行距细档，每本书单独保存。
  Typesetting: TXT auto layout, justification, line-start/end rules, hanging punctuation, finer spacing, saved per book.
- 显示：刷新方式合并为“清晰/柔和”两档；残影清理更勤，读完书回首页必清；全局夜间反色模式；小字出字更实。
  Display: two refresh modes (Crisp/Soft), more frequent ghost cleaning, global night (inverted) mode, crisper small text.
- 图片：缩图改面积平均，自动色阶、灰阶曲线、抖动可选，封面和漫画更细腻。
  Images: area-average downscaling, auto levels, gray curve and selectable dithering for smoother covers and comics.
- 首页与书架：首页卡片组可切换小组件，阅读手帐（手记/月历/书摘）；书架封面墙、状态筛选、拼音搜索，可指定 TF 卡目录作书架。
  Home and shelf: switchable widget cards, reading journal, cover wall with filters and pinyin search, a custom TF-card folder as a shelf.
- 屏保：全部重做，新增阅读小票和透明图片屏保（PNG 放进 TF 卡 .ajie/overlay）。
  Screensavers: all redrawn; new reading-ticket and transparent-image savers.
- 按键：游戏里左右键当选择键，学习和工具类应用也支持实体键。
  Keys: left/right keys select in games; study and tool apps use the hardware keys too.
- 系统：开机和唤醒更快，反色切换更快；在线更新能看更新说明，可选择立即更新、暂不更新或跳过此版本。
  System: faster boot, wake and night-mode switching; online updates show release notes with Update now / Later / Skip this version.
- 可靠性：电源键快速连按不再丢键，锁屏时按键能立刻唤醒；删书时顺手清掉该书的逐书排版和阅读计划，这类数据改放扩展存储；开机画面更早出现。唤醒提速需要用网页安装重刷一次引导程序。
  Reliability: rapid power-key presses are no longer lost and a press while locking wakes at once; deleting a book also clears its per-book typesetting and reading plan, now kept in the extra storage; the boot screen appears sooner. The faster wake needs a one-time bootloader reflash through the web installer.

## 2026-11-29 · ajie · AJie 0.11.0

- 阅读：仿真翻页新增“快”档（默认，两帧关键帧后直接落定，约 0.45 s）；阅读刷新默认改为“灰阶平滑”（一步 GL16，无锯齿）；“清晰文字”改用更准的二值参数（0.10 px 加粗、阈值 144），墨量与灰阶相当；修复卷页、工具栏、加载提示后跟随 DU 欠驱动造成的残影（落定时反推欠驱动像素）。
  Reader: fast page-curl (default, ~0.45 s); default refresh is now one-step GL16 (no jaggies); better binary parameters for crisp text; fixed ghosting left by under-driven follow-DU frames.

## 2026-11-29 · ajie · AJie 0.10.0

- 阅读：仿真翻书动画；阅读专用刷新方式（清晰文字一步 DU / 灰阶平滑一步 GL16 / 每页 GC16 / 极速），去掉“先 DU 后补 GL16”的两段式；落定时按反色出发帧完整 DU 消残影；工具栏局部刷新；EPUB 索引缓存。
  Reader: page-curl animation; reading refresh modes that change the screen once per page; residual-image fix; partial toolbar refresh; EPUB index cache.
- 显示：文字清晰度（默认锐利）、自动 DU/GL16 选择、按残影面积的整屏刷新预算、温度接入；触摸中断驱动（编译开关，默认关）。见 docs/DISPLAY-NOTES.md。
  Display: text clarity presets, automatic DU/GL16 choice, area-based ghost budget, panel temperature; touch IRQ behind a build switch.
- 应用分类与六个新应用（画板、象棋、纸牌接龙、数织、摇骰子、节拍器）；系统：USB 传书、Calibre 无线、面板磁贴自定义、电源菜单、截屏、常亮、通知中心、充电自动同步。
  App categories and six new apps; system: USB mass storage, Calibre wireless, custom panel tiles, power menu, screenshots, keep-awake, notifications, charging sync.

## 2026-11-28 · ajie · AJie 0.9.0

- 阅读：漫画 CBZ / 扫描版 PDF / 图片文件夹（裁白边、九宫格放大）、竖排、简繁转换、生词释义、阅读计划、触摸锁、横屏与自动转屏；英文按词折行；修复预渲染线程释放竞态。
  Reader: CBZ / scanned PDF / image folders with auto-crop and 3×3 zoom, vertical text, Simplified↔Traditional, glossary, reading plan, touch lock, landscape and auto-rotate; whole-word wrapping for English; fixed a prerender free race.
- 系统：多用户、儿童模式、开机密码、主题选项。可靠性：延后 OTA 确认、安全模式、崩溃报告、网页升级码、NVS 进度淘汰与抢救、低电量策略、在线更新。
  System: multiple users, kid mode, PIN, theme options. Reliability: delayed OTA confirmation, safe mode, crash reports, web upgrade code, NVS progress eviction and rescue, low-battery policy, online updates.
- 性能：按字节绘制（像素级回归一致）、书库扫描缓存、锁屏解锁少清屏、静态缓冲移到 PSRAM、FATFS 快速寻址、关闭开机 PSRAM 自检、上屏耗时统计页。
  Performance: byte-wise drawing (pixel-identical), library scan cache, fewer lock/unlock clears, static buffers moved to PSRAM, FATFS fast seek, no boot PSRAM test, render/push timing page.

## 2026-11-28 · ajie · AJie 0.8.0

- 分区：内置字体移到 assets 资源分区，程序空间余量 5% → 28%；内置字库扩充到 GB2312 全部汉字、常用符号、希腊字母与 JLPT 汉字，并直接从 flash 映射读取、不占 PSRAM；新增 coredump 与 nvs_ext 分区。从 0.7.x 升级须网页安装或 USB 刷机。
  Partitions: the built-in font moved to an assets partition (app headroom 5% → 28%), now covering all of GB2312, common symbols, Greek and JLPT kanji, read in place from flash; new coredump and nvs_ext partitions. Upgrading from 0.7.x needs the web installer or USB.
- 新增：长按选词与生词本、划线批注与书摘导出、全书搜索；番茄钟、待办、便签、日程提醒、勿扰、定时开关机；RSS 订阅成书、稍后读、每日一篇、微信读书笔记；Home Assistant、多书架分类、备份恢复；ICS 日程、行情、状态卡片、TRMNL；诗词背诵、描红、卡片盒、公式；相框、习惯、秒表、计数器、记账、换算、乐谱；华容道、24 点、成语接龙、俄罗斯方块。应用页分页。
  New: word lookup and vocabulary list, highlights with notes and export, full-book search; pomodoro, to-dos, memos, reminders, do-not-disturb, scheduled power; RSS-to-ebook, read-later, daily article, WeRead notes; Home Assistant, shelves, backup and restore; ICS agenda, market board, status cards, TRMNL; poetry recitation, handwriting practice, flashcards, formulas; photo frame, habits, stopwatch, counter, ledger, converter, sheet music; Klotski, 24, idiom chain, Tetris. The apps grid pages.
- 构建：全局 -Os，字体、排版、解码、显示等热路径保持 -O2。
  Build: -Os globally, hot paths (font, layout, decoding, display) stay at -O2.

## 2026-11-28 · ajie · AJie 0.7.0

- 按键：左键下拉面板、中键首页、右键返回。设置页按行铺满每一页；多选一的设置单开选项页。
  Keys: left opens the panel, middle goes home, right goes back. Settings fill every page; multi-choice settings open their own option page.
- 阅读：Kindle 式翻页（无动画、即时出页，默认每 6 页整屏刷新一次，可调）；页脚贴底、行间均摊，目录和书签列表铺满。
  Reader: Kindle-style page turns (no animation, near-instant, full refresh every 6 pages by default); footer at the bottom with justified lines; TOC and bookmark lists fill the screen.
- 微信读书整本下载：断线自动重连、每章重试、断点续传、失败原因明确；网页传书大幅提速（关 Wi-Fi 省电、64 KB 对齐写卡、TCP 窗口 32 KB）。
  WeRead whole-book download: reconnects, per-chapter retries, resume and clear errors; much faster web transfer.
- 背单词加日语：JLPT N5–N1 词书（CC BY-SA 4.0）、假名键盘读音测验；内置字库补全假名。
  Vocabulary adds Japanese: JLPT N5–N1 books, kana keyboard reading quiz; kana in the built-in font.
- 电源键休眠默认改为“深睡”：短按即可唤醒（原来的“关机”要长按 1 秒才开机，仍可在设置里选）。
  The power key now sleeps in "deep sleep" by default, waking on a short press (power-off, which needs a 1 s hold, is still selectable).

## 2026-11-28 · ajie · AJie 0.6.0

- 刷新：新增并默认“流畅”——操作时只快刷变化处，停手约 1 秒后静默整理残影；操作中不再周期性闪黑。阅读器跟手翻页（拖到哪翻到哪，松手补完或退回），残影修复，开书与换章明显加快，插图按需探测、灰度直解。阅读时不再显示底部回首页把手。
  Refresh: new default "smooth" mode — fast updates of changed pixels, a quiet cleanup after input stops, no periodic black flash. Reader: finger-following page turns, ghosting fixed, much faster opening and chapter loads, lazy image probing and grayscale JPEG decode; no home handle while reading.
- 阅读字体与系统字体分开设置；新增背单词（ECDICT 词书、SM-2 复习、拼写测验）；网络诊断；7 个新组件（世界时钟、时间进度、月相、日出日落、节气节日、电量与存储、下一个成就）；屏保全部重做并新增“日历页”“方块拼贴”；OPDS 搜索与断点续传，坚果云/Alist/Nextcloud/群晖/古登堡等预设。
  Separate reading and system fonts; vocabulary trainer; network diagnostics; seven new widgets; redesigned screensavers plus two new ones; OPDS search and resumable downloads with cloud-drive and catalog presets.
- 时区可设（默认跟随天气城市），国外城市天气可用；方块风格加装饰元素（标题装饰线、印章、格子进度）。
  Time zone setting (follows the weather city by default) and weather for cities abroad; ornaments for the blocks style.

## 2026-11-28 · ajie · AJie 0.5.0

- 阅读器：插图直接排进正文（大图单独一页，点中间看大图）；页眉页脚每项可开关，全关即沉浸阅读；滑动翻页动画；行距、页边距、首行缩进、段间距；避头标点；修复读几页后“解析失败：内存不足”。
  Reader: inline illustrations (full-page for large ones, tap the middle to zoom); per-item header/footer switches, all off for immersive reading; slide page-turn animation; line spacing, margins, indent, paragraph spacing; line-start punctuation rules; fixes "out of memory" after a few pages.
- 下载字体（霞鹜文楷 Lite、朱雀仿宋、寒蝉端黑、得意黑，均为 OFL）；文件管理；KOReader 进度同步、OPDS 书库、WebDAV 下载与备份。
  Font downloads (four OFL fonts); file manager; KOReader progress sync, OPDS catalogs, WebDAV download and backup.
- 书架长按删除书；小组件页去掉与首页重复的时钟，改为今日目标环、天气、倒数日；统一为方块风格，去掉“简约”。
  Long-press to delete a book on the shelf; the widgets page drops the clock duplicated from home in favour of a daily-goal ring, weather and countdowns; blocks style only.
- 修复：USB 刷机改为分段写入，不再清掉 Wi-Fi、登录和设置。
  Fix: USB flashing now writes separate segments and no longer wipes Wi-Fi, logins and settings.

## 2026-11-28 · ajie · AJie 0.4.0

- 按 CrossMux 的功能体系补齐（界面沿用 AJie 风格）：阅读统计六卡首页、每日目标与达标标记、单书详情与预计剩余、月热力图与当日详情、年度柱状图、阅读档案雷达图；58 项成就与解锁弹窗。
  Feature parity with CrossMux in AJie style: stats home, daily goal, per-book detail, monthly heatmap and day detail, yearly bars, reading profile radar; 58 achievements with unlock popups.
- 待机页（老黄历宜忌/干支/冲煞/节气倒计时、随手写时钟、AJie 时钟），屏保新增“保留当前页”和“老黄历”。
  Standby page (almanac, hand-drawn clock, AJie clocks); new screensavers "keep current page" and "almanac".
- 阅读器：书签、自动翻页、读完卡片与下一本、状态行设置、阅读辅助线、截图、三分点按区。
  Reader: bookmarks, auto page turn, end-of-book card with next book, status line settings, guide line, screenshots, thirds tap zones.
- 新应用：扫雷、推箱子（155 关）、电子木鱼、计算器。修复：只有一本书时首页崩溃、微信读书二维码不显示、静态缓冲占内部内存。
  New apps: Minesweeper, Sokoban (155 levels), wooden fish, calculator. Fixes: home crash with one book, WeRead QR, internal-RAM static buffer.

## 2026-11-28 · ajie · AJie 0.2.0

- 全新界面：圆角卡片、线条图标、封面；首页时钟三种样式和可选小组件；小组件页；封面书架；分组卡片式设置。
  New UI with rounded cards, line icons and covers; three clock styles and a selectable home widget; widgets page; cover shelf; grouped settings.
- 阅读统计与热力图；屏保五种样式；微信读书（扫码登录、书架、整本缓存、进度同步）；传书网页重做（改名、下载、屏保图片）。
  Reading statistics and heatmap; five screensaver styles; WeRead (QR login, shelf, caching, progress sync); redesigned transfer page (rename, download, screensaver images).
- 去掉演示菜单，KEY3 回首页；内置字体补齐常用汉字。
  Removed the demo menu (KEY3 goes home); the built-in font covers common Hanzi.

## 2026-11-28 · ajie · AJie 0.1.0

- AJie 固件：开机进入 方块风格的方块桌面（首页 / 文件 / 应用 / 我的），顶边下滑打开下拉面板，底边上滑回桌面；开机画面换成标题、随机诗文和方格进度。说明见 [USER-GUIDE.zh-CN.md](USER-GUIDE.zh-CN.md)。
  AJie firmware: boots into a Blocks launcher (Home / Files / Apps / Me); swipe down from the top edge for the panel, up from the bottom edge for home; the splash shows a title, a random poem and cell progress.
- 传书连上 Wi-Fi 后用 SNTP 校准 PMU 时钟，状态行显示 UTC+8 时间。
  Transfer's Wi-Fi connection now sets the PMU clock via SNTP; the status line shows UTC+8 time.
- 删减诊断页：刷新矩阵、阅读对照、触摸、加速度计、电源、PMU、电源键、IOE。
  Trimmed diagnostic pages: refresh bench, reading comparison, touch, IMU, power, PMU, power key, IOE.

## 2026-10-09

- 锁屏：未单独选择时默认关机（EN=0，长按约 1 秒开机）。已保存的浅睡或深睡不变。
  Power-key lock defaults to power-off when no mode is stored. A saved light or deep choice stays.
- 空闲 2 分钟自动锁屏，睡眠档仍按已选的浅睡、深睡或关机。传书页停留期间不计时。
  Lock after 2 minutes idle, using the saved light, deep, or power-off mode. The transfer page does not count idle time.

## 2026-09-28 · UNSaWEN

- 阅读：进入书架先确认是否续读；ZIP目录连续读取、字宽测量不生成位图，当前章先排起始/续读页，其余分页分批补齐。
  Confirm resume before opening the last book; read ZIP directories sequentially, measure advances without rasterizing, and paginate the initial/resume pages before completing the chapter incrementally.
- EPUB插图：默认占位，点击后单独预览本地JPEG/PNG，返回保持正文位置；标题前的章首图片及同资源单独标为标题图，其他重复图片提示本次已读章节中最早出现的位置，开章不再反复解码重复图片。
  Show image placeholders and load local JPEG/PNG previews only on tap, returning to the same text position; label opening title images and matching resources separately, retaining earliest-visited hints for other repeated illustrations and avoid decoding images on chapter opening.
- 手势：滑动翻页阈值由120缩短到64像素，保留抬手提交、轻点容差和短拖取消。
  Reduce swipe distance from 120 to 64 pixels while retaining release-to-commit, tap tolerance and short-drag cancellation.
- EPUB：ZIP 条目、资源项及章节上限提高到 32768，使用固定窗口扫描ZIP目录和紧凑索引查找，标题按实际长度保存，OPF/导航上限4 MiB；打开和排版显示等待提示，失败显示具体原因。
  Raise EPUB ZIP, manifest and spine limits to 32768, scan ZIP directories through a fixed window, use compact indexed lookup and actual-length titles, and allow 4 MiB OPF/navigation metadata; show parsing/layout wait hints and failure reasons.
- WiFi：TF 卡支持上传完整 TTF 字体，32 MiB 上限、同名确认、提交前结构校验及中断恢复；传书期间暂停卡上字体读取，离页恢复。
  Upload complete TTF fonts to TF over WiFi with a 32 MiB limit, confirmed replacement, pre-commit structural checks and interruption recovery; suspend card font reads during transfer and resume on exit.
- 部署：随仓库提供未修改的 ChillDuanSans VF v1.30、原 OFL-1.1 许可和来源校验；内置子集命名为 Read Pico UI，保留原版权与许可。
  Bundle unmodified ChillDuanSans VF v1.30, original OFL-1.1 terms and source verification; name the embedded subset Read Pico UI and retain attribution and licensing.

## 2026-09-27 · UNSaWEN

- EPUB 图片位置增加“[图片]”占位，避免纯图片章节显示为空白；暂不解码图片。
  Show “[图片]” placeholders at EPUB image positions so image-only chapters are visible; image decoding is not yet supported.

- 修复长篇 EPUB 因条目或章节超过 512 而无法打开的问题；上限提高到 2048，单资源解压上限仍为 2 MiB。
  Fix long EPUBs failing to open above 512 entries or chapters; raise the limit to 2048 while retaining the 2 MiB uncompressed resource limit.

- 图书阅读：支持 TF 卡或内置存储的 UTF-8/GBK TXT 与纯文本 EPUB，目录、逐书续读、字号、手势翻页及默认关闭的实验晃动翻页。
  Read UTF-8/GBK TXT and text-only EPUB from TF or internal storage, with a TOC, per-book resume, font sizes, gestures and optional experimental shake-to-turn.
- 图书管理：增加拼音/首字母/英文搜索、来源筛选、名称/最近阅读排序、详情，以及分别确认的单本/批量删除和清进度。
  Add pinyin/initials/English search, source filters, name/recent sorting, details and separately confirmed single/batch deletion or progress reset.
- WiFi 传书：支持设备热点和已有网络、触屏/网页配网、连接与网址二维码；网页管理当前存储，支持确认替换、取消和重试；停止后返回进入前的位置。
  Transfer over the device hotspot or an existing network, with touchscreen/web provisioning and connection/URL QR codes. Manage current storage in the browser, confirm replacements, cancel or retry uploads, and return to the entry location on stop.
- 可靠性：处理保存失败与部分成功重试、中文文件名和覆盖中断恢复；修复显示欠载后相位队列残留导致的死锁；检测 TF 失效后停止相关消费者并回退字体，插回后需显式重挂。
  Handle save failures, partial-operation retries, Chinese filenames and interrupted replacements. Fix a display queue deadlock after underrun; stop affected consumers and fall back fonts on TF loss, requiring explicit remount after reinsertion.
