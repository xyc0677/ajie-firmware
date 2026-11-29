# AJie 阅读体验调研：回归阅读器的本质

调研日期：2026-11-29。只做调研与方案，没有改代码。

**证据等级约定**
- 【有证据】：能指到具体网页，且原文确实这么说。
- 【弱证据】：来自论坛/博客个例或厂商自述，只能当线索。
- 【推测】：我们的推断，没有找到来源支持。

**调研的局限（先说清楚）**：本次搜索工具返回的多是摘要，没能抓取 Reddit、知乎、V2EX 的原帖正文，也没能打开 KOReader 官方用户指南的具体条目。所以“用户口碑”部分只有零散的论坛与评测结论，不是系统的问卷或统计。凡是没查到的（静读天下、多看的细节评价，KOReader 的 gamma/断字文档，Readest 的取词与复习），本文都标了“未查到”，没有硬写。

---

## 1. AJie 现有阅读能力盘点（读代码得出，非网络来源）

代码规模：`main/apps/app_book.c` 约 4600 行，`ajie_reader_*.c` 五个文件，`main/book/*` 约 20 个文件。

| 类别 | 现状 | 位置 |
|---|---|---|
| 格式 | TXT（UTF-8/GBK）、EPUB、CBZ、图片文件夹、纯图片 PDF；**没有 MOBI/AZW3、没有文字型 PDF** | `book_txt.c` `book_epub.c` `book_comic.c` |
| 排版 | 字号、行距 7 档、边距、段距、缩进、字距、字重、两端对齐、避头尾、悬挂、中西文间距、辅助线、阅读背景、竖排、简繁转换、横屏；逐书保存；TXT 自动排版 | `ajie_reader_extras.c` `book_layout.c` |
| 字体 | 内置 ChillDuanSans 子集 + TF 卡字体，阅读/系统字体分槽，缺字回退，覆盖率提示 | `ttf_font.c` `app_ajie_fonts.c` |
| 导航 | 目录（含 EPUB 原生）、书签、全书搜索、跳转、进度条页脚、阅读计划 | `app_book.c` `ajie_book_search.c` `ajie_bookmarks.c` |
| 批注 | 长按选词、划线、笔记、书摘列表、EPUB 同章脚注弹窗 | `ajie_highlights.c` `ajie_reader_marks.c` `html_text.c` |
| 查词 | 选词即查（ECDICT 词书），英文难词行内释义（双语对照）；生词本/闪卡 | `ajie_gloss.c` `ajie_words.c` `app_ajie_flashcards.c` |
| 同步 | KOReader sync（kosync）、WebDAV/OPDS（在 sync 与 subs 模块）、WeRead 直连、网页传书 | `ajie_kosync.c` `app_ajie_sync.c` `app_ajie_weread.c` |
| 统计 | 阅读时长、连续天数、热力图、手帐、成就 | `ajie_stats.c` `app_ajie_stats*.c` |
| 操作 | 触摸点击分区（九宫格可配）、滑动、按键翻页、电源键翻页、晃动翻页、自动翻页、触摸锁、转屏 | `app_book.c` `app_loop.c` |
| 刷新 | 清晰文字（DU）、灰阶平滑（GL16）、每页全刷、极速、先快后精；翻页动画 11 档（默认关）；整屏刷新间隔 | `display.c` `ajie_reader_*` |
| 书库 | 封面/列表/书架三种视图，状态筛选，拼音检索，多书架分类，封面缓存 | `app_ajie_shelf.c` `ajie_library.c` |

**我们的实测翻页延迟**（来自本次会话串口日志，不是网络资料）：“清晰文字”约 0.27 s，“灰阶平滑”约 0.47 s；电源键翻页要等上一页刷新完才被固件读到（日志里按键事件的 age 为 60–250 ms）。

**缺口（从代码里看出的，无页脚“本章剩余时间/页数”显示）**：页脚没有“本章剩余”“全书剩余时间”；没有 MOBI/AZW3；没有文字型 PDF 重排；字体/排版没有“预览”；断点续读没有“回到上次位置”之外的提示；没有按章节的剩余页数。

---

## 2. 外部资料：专业阅读器的体验要点

### 2.1 KOReader
- 【有证据】KOReader 定位为面向墨水屏的文档阅读器，界面避免会引起闪烁/残影的灰阶；同时支持 PDF、DjVu、CBZ 和 EPUB、MOBI 等，页边距可任意调整、可覆盖行距、可用外部字体与样式。
  来源：[Linux Magazine 评测](https://www.linux-magazine.com/Issues/2022/263/KOReader-E-reader)、[LWN 评测](https://lwn.net/SubscriberLink/889171/6a39f58eba9a81d1/)、[项目页](https://github.com/koreader/koreader/)
- 【有证据】代价是学习成本：LWN 评测者说它适合“愿意花时间调旋钮的用户”，并指出改字号会让整本重新排版。
  来源：[LWN](https://lwn.net/SubscriberLink/889171/6a39f58eba9a81d1/)
- 【有证据】KOReader 自带词典查词（长按取词）、高亮与笔记、阅读统计、词汇本、进度同步；不含商业词典，免费词典质量参差。
  来源：[cameracode.coffee 语言学习](https://cameracode.coffee/koreader-language-learning)、[项目页](https://github.com/koreader/koreader/)
- 【有证据】KOReader 有“样式微调（style tweaks）”，可对不规范的书做 CSS 修正，且可把大量动作绑定到手势。
  来源：[MobileRead 帖](https://www.mobileread.com/forums/showthread.php?p=4245142)、[官方 wiki](https://github.com/koreader/koreader/wiki/)
- 【弱证据】论坛里关于整屏刷新间隔存在分歧：有人几乎不见，有人要设成每页；还有“避免强制黑闪”选项会影响整屏刷新。
  来源：[MobileRead 帖](https://www.mobileread.com/forums/showthread.php?p=4539653)
- 【未查到】KOReader 的断字、字体 gamma、页脚进度条的官方说明（搜索没有命中具体条目）。

### 2.2 Kindle / Kobo
- 【有证据】Kindle 页脚可在“页码/本章剩余时间/全书剩余时间/位置”之间轮换，点左下角切换，可关闭；时间估计来自你的阅读速度，评测者说可能不准，一篇指南建议“把时间减去几分钟”。
  来源：[MakeUseOf](https://www.makeuseof.com/show-reading-progress-kindle/)、[the-ebook-reader](https://blog.the-ebook-reader.com/2024/08/09/last-kindle-update-changed-reading-progress-indicator-and-some-hate-it/)
- 【弱证据】Kobo 论坛：有用户说“全书/本章剩余时间太不准，更想要页数”。页码在很多书里不可用。
  来源：[MobileRead 帖](https://www.mobileread.com/forums/showthread.php?p=2582342)
- 【有证据】Kindle 默认每 3–4 次翻页整屏刷新一次，可改为每页全刷；有人认为这是“无黑闪的快翻页”与“文字清晰”之间的取舍；也有人即使开了每页刷新仍能看到上一页文字。
  来源：[iFixit 残影条目](https://www.ifixit.com/Wiki/Kindle_Paperwhite_12th_Gen_Screen_Ghosting)、[MobileRead](https://www.mobileread.com/forums/showthread.php?p=2246843)
- 【弱证据】Kobo 比 Kindle 提供更多排版调整（字号、边距、行高）。
  来源：[the-ebook-reader](https://blog.the-ebook-reader.com/2023/11/30/what-are-some-things-you-dont-like-about-kindles/)
- 【有证据】Kindle 自带“生词本”：查过的词自动进列表，可做闪卡复习（来源为 2016 年文章，可能已过时）。
  来源：[Dummies](https://dummies.com/article/how-to-use-vocabulary-builder-on-your-kindle-paperwhite-156833)

### 2.3 Boox NeoReader
- 【有证据】刷新模式分 Regal / HD / Speed：画质 Regal > HD > Speed，速度相反；整屏刷新可设为“深度”以减少残影。
  来源：[Boox 官方：刷新模式](https://help.boox.com/hc/en-us/articles/8569262708372-Refresh-Modes)、[Boox 官方：刷新设置](https://help.boox.com/hc/en-us/articles/10701492644372-Refresh-Settings)
- 【有证据】评测抱怨“要花时间摆弄刷新模式”，按应用选模式有时像杂活；翻页键手感好但并非每个应用都支持。
  来源：[TechRadar Go 7](https://www.techradar.com/tablets/ereaders/onyx-boox-go-7-review)、[Reviewed Boox Page](https://reviewed.com/tech/content/onyx-boox-page-review)
- 【有证据】Smart Button 可绑定单击、双击、长按三个动作。
  来源：[Boox 刷新设置/评测汇总](https://www.techradar.com/tablets/ereaders/onyx-boox-go-7-review)
- 【弱证据】有评测说速度/A2/X 模式的残影会明显影响可读性。
  来源：[myereader 的 Note 3 评测](https://myereader.substack.com/p/onyx-boox-note-3-review-fantastic-notehtml)

### 2.4 国内阅读软件（微信读书、多看、掌阅）
- 【弱证据】微信读书的好评点：界面干净、导入电子书解析稳定、社交不强迫、没有网文广告位、排版好。差评：书架数量限制、近来差评增多。
  来源：[知乎回答](https://www.zhihu.com/tardis/jm/ans/2025960280220280203)、[V2EX](https://v2ex.com/t/997311)、[少数派 11 款阅读应用比较](https://sspai.com/post/79960)
- 【弱证据】对比多看：多看“做到还行”，但很多功能不及微信读书，且自己导入资源。
  来源：[知乎回答](https://www.zhihu.com/tardis/jm/ans/2012631761063006655)
- 【未查到】静读天下（Moon+ Reader）与多看的具体功能评价；划线/想法/阅读时长的细节对比。

### 2.5 国内墨水屏用户的痛点
- 【弱证据】翻页等待与残影是最常见的吐槽：有人用 Kindle Oasis 3 每次翻页等 0.5–0.8 秒、连续翻页残影越来越重，PDF 翻一页要等两三秒；有人因此卖掉设备。厂商文章宣称“增压驱动/快刷引擎”可明显缓解（厂商自述，需谨慎）。
  来源：[知乎](https://www.zhihu.com/tardis/jm/ans/2043281022117230223)、[汉王 Clear7 体验文](https://www.zhihu.com/tardis/jm/art/2026999397523695545)
- 【弱证据】另一类意见：如果不是重度阅读，应选“有其他功能”的机型，否则容易闲置。这条恰好是对“阅读器要不要塞很多功能”的反面参考。
  来源：[知乎](https://www.zhihu.com/tardis/jm/art/2024948064050233451)

---

## 3. 外部资料：墨水屏阅读的人因细节

| 主题 | 结论 | 等级 | 来源 |
|---|---|---|---|
| 响应时间 | 0.1 s 内像“即时”；0.1–1 s 感觉是机器在响应；超过 1 s 用户会注意到在等 | 【有证据】 | [NN/g 三个响应时间界限](https://www.nngroup.com/alertbox/timeframes.html) |
| 行宽 | 印刷与屏幕研究普遍认为每行约 45–75 个字符，66 是常被引用的“甜点”；读得最快的行更长（约 100），但读者更喜欢中等行长；手机建议 30–50 | 【有证据】（拉丁文字） | [Baymard](https://baymard.com/blog/line-length-readability)、[文献综述](https://journals.uc.edu/index.php/vl/article/view/5765)、[O'Reilly](https://oreilly.com/library/view/100-things-every/9780132658638/ch18.html) |
| 中文行宽 | **没有查到中文每行字数的研究**。CLREQ 只确认中文汉字和标点原则上是 1:1 方块；避头尾等条文没能抓取 | 【未查到】 | [W3C CLREQ](https://www.w3.org/TR/clreq/) |
| 孤行寡行 | W3C 把 widow/orphan 列为单栏分页的核心要求；Adobe 说小的可接受，优先可读性；回流电子书里很难手工控制 | 【有证据】 | [W3C dpub 分页需求](https://www.w3.org/TR/dpub-latinreq)、[Adobe](https://www.adobe.com/sg/creativecloud/design/discover/typography/widows-and-orphans.html)、[Pressbooks](https://pressbooks.nebraska.edu/guide/chapter/widows-orphans-and-bottom-balancing/) |
| 章首留白/首字下沉 | 亚马逊 KDP 要求首字下沉用相对单位并与正文顶对齐；**章首留白没有查到专门依据** | 【有证据】/【未查到】 | [KDP 帮助](https://kdp.amazon.com/nl_NL/help/topic/G201506450) |
| 误触翻页 | 用户抱怨边缘误触；Kobo 有“防误触”帮助页（默认靠滑动翻页）；有人提议可关闭全屏触摸，只留小翻页区；翻页键被反复要求；统计数据缺失 | 【弱证据】 | [Kobo 帮助](https://help.kobo.com/hc/en-us/articles/21346752946839-Prevent-accidental-page-turns-while-reading)、[the-ebook-reader](https://blog.the-ebook-reader.com/2015/08/04/do-you-want-page-turn-buttons-on-your-ebook-reader/)、[Medium](https://medium.com/usable-or-not/let-me-touch-my-words-again-7b48e2f26ab) |
| 同步 | KOReader 官方同步服务只同步进度；以文件名当校验可能对不上；社区服务（如 crosspoint-sync）称“按设备记最新位置”避免来回跳 | 【有证据】 | [koreader-sync-server](https://www.github.com/koreader/koreader-sync-server)、[Readest wiki](https://github.com/readest/readest/wiki/Sync-with-Koreader-devices)、[crosspoint-sync](https://github.com/crosspoint-reader/crosspoint-sync) |
| 取词复习 | KOReader 长按取词，可用 Anki 插件一键做卡；Kindle 有内置生词本与闪卡 | 【有证据】 | [cameracode.coffee](https://cameracode.coffee/koreader-language-learning)、[Anki 插件](https://www.github.com/Ajatt-Tools/anki.koplugin) |
| 休眠回原页、电池续航、大文件打开速度、书库元数据/系列 | **本次没有查到可引用的来源** | 【未查到】 | — |

---

## 4. “回归本质”的取舍

**我们的判断（推测，非外部证据）**：阅读器的核心回路是“找到书 → 打开 → 翻页 → 看懂（词典/注释）→ 记住（划线/生词）→ 下次接着读”。不在这条回路上的东西，不该出现在阅读路径上。外部证据里与此相呼应的只有：Boox 评测抱怨“要摆弄刷新模式”、KOReader 评测说“旋钮太多有学习成本”、一条知乎意见说“不重度阅读就别买功能多的”（后两条是弱证据）。

### 4.1 建议降级/收起（放进“应用”，不打扰阅读路径）【推测】
1. **小游戏（2048、俄罗斯方块、推箱子、华容道、数独、五子棋、象棋、扫雷、数织、纸牌、24 点、骰子、木鱼）**：已在“应用”里，保持原位但不要在首页、下拉面板、设置里露出入口。
2. **首页小组件卡片组**：默认只留“在读书卡”，其余组件默认关；用户主动加才出现。（我们刚恢复了卡片组，建议默认值改成只有 1 张。）
3. **翻页动画 11 档**：默认关是对的；设置里收进“高级”，不要和排版选项并列。
4. **屏保 10 种**：保留，但默认用“封面/续读”，其余放“更多”。
5. **成就弹窗、连续天数、热力图**：保留统计页，但**阅读中不弹出**（成就弹窗默认关）。
6. **刷新方式 5 种 + 系统刷新 3 种**：这是用户最常被迫理解的一组，建议合并成“阅读：清晰 / 柔和”两档，细项放高级。

### 4.2 建议补齐/强化（阅读基础）

| 优先级 | 建议 | 理由 | 难度 | 改动点 |
|---|---|---|---|---|
| P0 | 翻页响应：翻页期间也接住下一次按键/点击（输入队列），连续翻页只落定最后一页 | NN/g：>0.1 s 不再“即时”；我们日志里按键被读到时已过去 60–250 ms；国内用户最大吐槽就是翻页慢与残影 | 中 | `app_loop.c` 主循环、`app_book.c` 的 `turn_page_by`/`land()` |
| P0 | 页脚增加“本章剩余页数/时间”“全书剩余时间”（可轮换） | Kindle 有且被广泛使用；缺这一项是我们页脚最明显的空白 | 低 | `ajie_reader_extras.c`（页脚项）、`ajie_stats.c`（速度） |
| P0 | 残影/黑闪取舍用“每 N 页整屏刷新”一个旋钮表达，并给出默认 6–10 页 | Kindle 默认 3–4 页；用户争议的是黑闪频率，不是有没有 | 低 | 已有 `AJ_RX_S_FLASH`，只需把设置面板简化 |
| P1 | 文字型 PDF 与 MOBI/AZW3 | KOReader 以格式覆盖广著称；用户书库里常有这些 | 高（要新解析器与流式排版） | `book_source.c` 加格式分派；新文件 `book_mobi.c` |
| P1 | 防误触：可配“只滑动翻页/只边缘点击”，与现有点击分区合并成一页 | Kobo 有；多个用户抱怨误触 | 低 | `ajie_reader_extras.c` 的 `AJ_RX_S_TAPZONE` 增“仅滑动”预设 |
| P1 | 取词体验：选词范围微调手柄、词典优先级、查词后一键加入生词本 | 取词准确度是阅读器口碑重点（KOReader/Kindle 都围绕它） | 中 | `ajie_reader_marks.c`、`ajie_words.c` |
| P1 | 孤行寡行控制（避免页尾孤行/页首孤行） | W3C 列为核心分页要求；回流书里尤其明显 | 中 | `book_layout.c` 分页处加 1 行回退/前移 |
| P1 | 休眠唤醒回到原页并显示“上次读到第 X 页”提示条 | 断点续读是核心回路；本次没有查到外部来源，这里属推测 | 低 | `app_book.c` 进入时 toast |
| P2 | 大文件打开速度与首屏先出（先排首页后台排其余） | 阅读器口碑常见项；未查到数据，属推测 | 中 | `book_layout.c` 已有增量排版，可进一步缩短首屏 |
| P2 | 书库元数据（作者、系列、排序）与 Calibre/OPDS 元数据对齐 | 本次没有查到来源，属推测 | 中 | `ajie_library.c` 解析 EPUB opf 系列字段 |
| P2 | 同步冲突策略：多设备“最新位置赢”并提示 | crosspoint-sync 的做法，避免进度来回跳 | 低 | `ajie_kosync.c` |

---

## 5. 来源清单（本次实际检索到的）

- KOReader：[项目](https://github.com/koreader/koreader/)、[wiki](https://github.com/koreader/koreader/wiki/)、[Linux Magazine](https://www.linux-magazine.com/Issues/2022/263/KOReader-E-reader)、[LWN](https://lwn.net/SubscriberLink/889171/6a39f58eba9a81d1/)、[语言学习](https://cameracode.coffee/koreader-language-learning)、[Anki 插件](https://www.github.com/Ajatt-Tools/anki.koplugin)、[同步服务](https://www.github.com/koreader/koreader-sync-server)
- Kindle/Kobo：[iFixit 残影](https://www.ifixit.com/Wiki/Kindle_Paperwhite_12th_Gen_Screen_Ghosting)、[MakeUseOf 进度](https://www.makeuseof.com/show-reading-progress-kindle/)、[the-ebook-reader](https://blog.the-ebook-reader.com/2023/11/30/what-are-some-things-you-dont-like-about-kindles/)、[Kobo 防误触](https://help.kobo.com/hc/en-us/articles/21346752946839-Prevent-accidental-page-turns-while-reading)
- Boox：[刷新模式](https://help.boox.com/hc/en-us/articles/8569262708372-Refresh-Modes)、[刷新设置](https://help.boox.com/hc/en-us/articles/10701492644372-Refresh-Settings)、[TechRadar](https://www.techradar.com/tablets/ereaders/onyx-boox-go-7-review)
- 排版：[Baymard 行宽](https://baymard.com/blog/line-length-readability)、[行长文献综述](https://journals.uc.edu/index.php/vl/article/view/5765)、[W3C CLREQ](https://www.w3.org/TR/clreq/)、[W3C 分页](https://www.w3.org/TR/dpub-latinreq)、[Adobe 孤行寡行](https://www.adobe.com/sg/creativecloud/design/discover/typography/widows-and-orphans.html)、[KDP 帮助](https://kdp.amazon.com/nl_NL/help/topic/G201506450)
- 响应时间：[NN/g](https://www.nngroup.com/alertbox/timeframes.html)
- 国内：[少数派 11 款阅读应用](https://sspai.com/post/79960)、[V2EX](https://v2ex.com/t/997311)、[知乎（残影/翻页）](https://www.zhihu.com/tardis/jm/ans/2043281022117230223)
