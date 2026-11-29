# AJie 墨水屏显示体验调研（图片 / 文字 / 刷新 / 界面 / 省电）

> 2026-11-29。只做调研与方案，没有改代码。
> 本文**不重复** [DISPLAY-NOTES.md](DISPLAY-NOTES.md) 已有的结论（电泳原理、GC16/GL16/DU、epdiy 差分、社区去残影、水波纹等），只写“我们还没做、或做得不够”的部分。
> 约束（所有建议都按这个筛）：E0470 单温度波形且**不能改波形表**（保修）、epdiy 同步单区域推屏、ESP32-S3 + 8 MB PSRAM、16 级灰（实际约 11 级可分辨）、方块风格纯黑白无灰字。
> 证据分级：**【证据】** = 有链接的一手/准一手来源；**【推测】** = 我基于原理或相邻来源的推断；**【本地】** = 在我们代码里直接核对过。
> 方法说明：本次环境里能直接抓取网页的工具只有 curl，部分页面（KOReader 用户指南、Peter 的 epaper 笔记、ra8 issue、KCC 说明）抓到了正文，其余只拿到搜索摘要，已逐条标明。

---

## 0. 先看我们现在的图片/文字管线（【本地】核对）

| 环节 | 现状 | 出处 |
| --- | --- | --- |
| JPEG 缩小 | tjpgd 先按 1/2、1/4、1/8 做 DCT 缩放，再用**最近邻**把块映射到目标尺寸 | `main/book/book_image.c` `jpeg_write()`（“map nearest-neighbour”） |
| 漫画区域解码 | 同样是最近邻映射（“Region decoding … nearest neighbour”） | `book_image.c` 约 305 行、`book_comic.c` |
| 灰度→16 级 | `aj_blit_gray` 固定 4×4 Bayer 有序抖动，**没有** gamma/色调 LUT，没有自动色阶 | `main/ui/ajie_ui.c` `k_bayer`、`aj_blit_gray` |
| 文字出字 | 按槽的色调曲线（lo/hi/gamma）+ 分数加粗（光栅时膨胀）+ 二值阈值；stb_truetype，**无 hinting、无字距（kerning）表** | `main/font/ttf_font.c` “AJie 出字清晰度” |
| 全刷触发 | 残影预算（面积×波形权重×温度系数）、DU 连数上限、读完书回主页强制 GC16；**不看页面是否含图** | `main/display.c`、`main/app/app_loop.c` |

结论：文字管线已经比较完整；**图片管线几乎是空白**（缩小用最近邻、抖动前没有色调映射），这是收益最大的一块。

---

## 1. 图片显示质量

### 1.1 调研结论

1. **顺序：先缩放，最后才抖动。** KCC（Kindle Comic Converter）的开发者 NiLuJe 的建议是“先在原图上做色彩校正，再缩放，再转灰度，最后抖动”，理由是抖动是**破坏性**操作，必须放在最后。【证据，搜索摘要】<https://www.mobileread.com/forums/showthread.php?t=207461&page=85>
   KOReader 用户指南也写了同一件事的反面：让 KOReader 在阅读时自己缩小图片“不推荐”，因为它“在缩放**之前**加了一遍抖动”，会损失画质；建议预先缩到屏幕分辨率。【证据，抓到正文】<https://koreader.rocks/user_guide/>
   → 我们的 `最近邻缩小 → Bayer` 顺序本身没错（抖动在最后），但**缩小用最近邻**会产生锯齿/摩尔纹，漫画网点（screentone）尤其明显。【推测：最近邻对高频网点缩小必然混叠，这是通用图像处理常识；我们没有量化对比】
2. **灰阶压缩到 16 级会出现色带。** 一个同样面向 16 级灰阶阅读器的开源固件 issue 写明：256 级硬量化到 16 级会在平滑区域出现可见台阶，所以要加软件抖动。【证据】<https://github.com/bsikar/ra8-firmware/issues/475>
3. **抖动算法的取舍（墨水屏特有）：**
   - **误差扩散（Floyd–Steinberg / Atkinson / Jarvis）**：画质最好，但每个像素依赖前面像素的结果。Peter 的 e-paper 笔记指出两个问题：一个光标移动一像素会让整片误差扩散结果跟着变（他称“闪电效应”），再叠加墨水屏轻微残影，会留下持久的灰色闪电；并且无法并行、难做局部刷新（改一个小区域要重算其下方/周围）。他的结论：通用界面不适合，只在静态图/16 级灰模式里保留。【证据，抓到正文】<https://peterme.net/building-an-epaper-laptop-dithering.html>
   - 另一份开发日志在固定场景里测得：Floyd–Steinberg 帧间约 12.6% 的点会变，Bayer / 蓝噪声约 0.04%。【证据，搜索摘要】<https://welshrich.itch.io/by-safe-hand/devlog/1791439/why-my-game-uses-the-dither-that-looks-worst-in-a-screenshot>
   - **有序抖动（Bayer / 蓝噪声）**：每像素只看自己的位置和值，无依赖、可局部刷新、结果稳定、翻页前后同一区域像素不变（对“局部刷新不产生新残影”友好）。缺点：Bayer 图案可见；蓝噪声更自然但会让**文字硬边变软**（transition problem）。【证据，同上 Peter 笔记】
   - **Bayer vs 蓝噪声在真实墨水屏上哪个好看，来源互相矛盾**：Peter 说在实际面板上 Bayer 反而更好、蓝噪声略差；Plotcaster 把蓝噪声列为墨水屏首选（隐藏像素网格）。【证据，互相冲突】<https://peterme.net/building-an-epaper-laptop-dithering.html> ，<https://www.plotcaster.com/learn/dithering-algorithms-compared/> 。**不能凭文章下结论，要在我们这块屏上做 A/B。**
   - ra8 固件的设计决定也选“蓝噪声（void-and-cluster）阈值掩码，**不用**误差扩散”，理由正是：确定性、逐像素独立、瓦片之间无接缝、可并行、缩放后可重新抖动。【证据】<https://github.com/bsikar/ra8-firmware/issues/475>
4. **16 级灰在屏上不是等间距的。** ra8 的另一个 issue 提出“按面板做灰阶 LUT：先去 gamma，再映射到面板真实的 16 级响应，最后抖动”，并写明线性色调→“看起来像哪一级”的映射是**面板相关**的，需要台架实测。【证据】<https://github.com/bsikar/ra8-firmware/issues/479> 。E Ink 波形文档把 16 个灰阶分配给偶数像素状态（0、2、4…30，0 黑 30 白），驱动电压随批次不同。【证据，搜索摘要】<https://www.waveshare.net/w/upload/c/c4/E-paper-mode-declaration.pdf> 。我们 `e0470_epaper_waveform.h` 的备注也是“约 11 级可分辨”。【本地】
5. **gamma / 对比度预处理：没有统一答案。** KCC 当前版本 gamma 默认已改为 1.0（关），旧默认是 1.8（用于发灰的图）；有用户反映旧“自动”约等于 1.3。【证据，搜索摘要】<https://github.com/ciromattia/kcc> 。KOReader 的“对比度”对文字和图片**同时**生效，调太高图片会变暗。【证据，抓到正文】<https://koreader.rocks/user_guide/> 。→ 对封面/漫画，更稳的是**自动色阶（按直方图拉伸黑白点）**而不是固定 gamma。【推测】
6. **漫画缩放用什么滤波：** KCC 把图缩到目标设备原生分辨率；我没有找到文档**确认** KCC 用 Lanczos，不下结论。【证据缺口】<https://github.com/kato-megumi/Kindle-Comic-Converter/blob/master/README.md> 。对我们（ESP32 无 FPU 友好）更实际的是**面积平均（box filter）**：整数运算、对网点抗混叠最有效，质量接近 Lanczos 的主要好处。【推测】
7. **漫画阅读交互：** KOReader 提供“页面裁边（Page Crop）”“缩放到裁边后区域”“漫画面板放大（检测矩形边框，长按放大单个分镜）”“白色阈值（White Threshold）”等。【证据，抓到正文】<https://futurion.blog/koreader-settings-for-manga-and-comics-cbz-files-right-to-left-page-turns-and-contrast-on-e-ink/> 。我们已有 RTL、九宫格放大，缺**自动裁白边**。

### 1.2 建议

| 优先级 | 建议 | 难度 | 改动点 |
| --- | --- | --- | --- |
| **P0** | 缩小改**面积平均（box）**，替换最近邻；先用 tjpgd 的 1/2、1/4、1/8 DCT 缩放接近目标（已有），余下的比例用整数 box 平均 | 中（半天） | `book_image.c` `jpeg_write()`、漫画区域解码回调；输出仍是 8 位灰度，抖动不变 |
| **P0** | 含图页面用**更干净的刷新**：页面里有插图/封面/漫画时，整页推屏走 GL16 far-start 或 GC16（KOReader 默认“有图页面总闪一次”，可关） | 低（几行） | `app_book.c` `land()` 判断 `s_cur_gray`/有图；`display.c` 预算里给图片页加权。依据：KOReader 指南“Always flash on pages with images”【证据】<https://koreader.rocks/user_guide/> |
| **P1** | **自动色阶**（封面/漫画）：解码后统计直方图，取 0.5% / 99.5% 分位拉伸；漫画可再加“白色阈值”（≥N 的一律推白，去掉扫描底色） | 低（一个 256 项 LUT） | `book_image.c` 解码出口；设置里加 开/关 |
| **P1** | **面板灰阶 LUT**：抖动前先把 0–255 通过一张 16/256 项 LUT 映射（先用 gamma≈1.0–1.4 的近似，再用实机灰阶台阶照片微调） | 中（需要实机拍灰阶条） | `ajie_ui.c` `aj_blit_gray()`、漫画/封面绘制；LUT 放 `ajie_prefs` 可调 |
| **P1** | **Bayer 与蓝噪声做 A/B 开关**：保留 4×4 Bayer，新增 64×64 蓝噪声阈值表（4 KB，可内置生成脚本生成），设置里“图片抖动：有序/蓝噪声”，实机对比封面与漫画 | 中 | `ajie_ui.c` 抖动内核；新增 `tools/gen_bluenoise.py` |
| **P2** | 漫画**自动裁白边**（按行/列统计找内容包围盒，缓存到进度记录） | 中 | `ajie_reader_comic.c` |
| **P2** | 点击图片全屏查看 + 双击放大（目前有九宫格放大，插图点开预览已有） | 低 | 已有基础，补手势 |
| 不建议 | 误差扩散（Floyd–Steinberg/Atkinson）用于阅读页 | — | 理由见 1.1 第 3 条（局部刷新/残影不稳定）。若要“静态大图最高画质”，只能做成封面详情页专用、且整页 GC16 |

---

## 2. 文字显示

### 2.1 调研结论

1. **“对比度”与“字重”是两种不同的变黑方法。** KOReader 指南明确写：Contrast 不改字宽、全书页数不变；Font weight 会改字宽、页数会变；两者可同时用；并建议从 **+1** 起步，细字体可能要 +2；还指出字体不是为墨水屏设计的，所以要靠加粗补偿。【证据，抓到正文】<https://koreader.rocks/user_guide/>
   → 我们的“字重微调（阅读设置）”走的是光栅时**分数膨胀**（`ttf_embolden`），不改步进量、不改页数，在原理上等价于 KOReader 的“Contrast”那一类，是好做法。【本地 + 推测】
2. **FreeType stem darkening 的前提是“线性混合 + gamma 校正”。** FreeType 文档说它用于改善低 DPI 屏幕上小字号的可读性，但**只有在渲染系统做线性 alpha 混合和 gamma 校正时才应使用**；默认关闭，副作用是字形会“变瘦”。【证据，搜索摘要】<https://nikramakrishnan.github.io/freetype-web-jekyll/docs/text-rendering-general.html> ，<http://freetype.org/freetype2/docs/reference/ft2-properties.html> 。墨水屏项目 Free-Ink SDK 已经在 FreeType 后端加了**字重、倾斜、stem darkening、四档 hinting（原生/自动/轻/关）、单色渲染、连字（ffi 等）**。【证据，抓到正文】<https://github.com/Free-Ink/freeink-sdk/pull/111>
   → 我们用 stb_truetype，没有 hinting；用“膨胀 + 色调曲线”代替 stem darkening，等效但缺少 hinting 带来的**横平竖直对齐**。【本地 + 推测】
3. **Hinting：** KOReader 默认用 FreeType 自动 hinting，并提供“关 / 字体内置 / FreeType 自动”三档。【证据，抓到正文】<https://koreader.rocks/user_guide/> 。stb_truetype 不做 hinting。
4. **亚像素渲染：** 墨水屏没有 RGB 子像素，**不适用**。（DISPLAY-NOTES §5 已写。）
5. **字距（kerning）：** KOReader 有“Font kerning”选项；Free-Ink 加了 GSUB 连字。【证据】同上。stb_truetype 只读 `kern` 表，不读 GPOS，所以现代字体的字距读不到。【本地：`ttf_font.c` 只用 `stbtt_GetGlyphHMetrics`】
6. **中文场景的实际影响：** 汉字是等宽方块，字距/连字对中文影响很小；**中西文混排的拉丁字母**才受影响。【推测】

### 2.2 建议

| 优先级 | 建议 | 难度 | 改动点 |
| --- | --- | --- | --- |
| **P1** | **按字号分档的出字参数**：当前是按“清晰度档位”统一一套；小字号（<26 px）与大字号（≥34 px）用不同的 加粗 / gamma / 阈值（小字号更粗更硬，大字号保持细腻）。做成表，实机各拍一张对比 | 低 | `ttf_font.c` `ttf_tone_t` 增加按 px 查表；`ajie_reader_extras` 的“字重微调”叠加其上 |
| **P1** | **基线/字高对齐（hinting 的廉价替代）**：每行基线取整到物理像素，x 高/大写高按字号取整，让横笔落在像素行上（汉字横画最受益）。不是真 hinting，只是行级对齐 | 中 | `book_layout.c` 绘制行基线、`ttf_font.c` 光栅偏移取整 |
| **P2** | 拉丁/数字用 GPOS 字距：仅当用户字体带 GPOS 且开关打开时，读 `kern` 之外的简单 pair kerning | 中偏高 | stb 不支持 GPOS，需自写小解析；收益小，列后 |
| **P2** | 连字（fi/ffi）：EPUB 英文书才有意义 | 中 | 排版引擎里按 GSUB 或硬编码 5 个常见连字 |
| 已做/不做 | 亚像素渲染（不适用）；stem darkening（已用膨胀+曲线等价替代） | — | — |

---

## 3. 刷新体验（只列新增项）

### 3.1 调研结论

1. **Regal 的内部不公开。** E Ink 自己的说法是波形细节属于知识产权不能分享；公开资料能确认的只是“Regal 是 GL16 系的减闪模式，通过主机端算法显著减少需要整屏闪的次数”，来源多为博客/零售商，**不是白皮书**。【证据，搜索摘要】<https://goodereader.com/blog/e-paper/e-ink-waveforms-are-a-closely-guarded-secret> 。我没有找到 E Ink 官方对 Regal / Carta 的公开白皮书；Glider 作者的说法是 REGAL 与 GL16 波形相同、差别在主机端（DISPLAY-NOTES §2 已引）。
2. **KOReader 的调度可借鉴的三点**（用户指南正文）：
   - 全刷间隔可以**分别设置**：“Full refresh rate（总是）/（非夜间）/（夜间）”——夜间模式单独一个间隔。
   - “含图页面总是闪”（见 1.2 P0）。
   - 章节切换可选总是全刷。
   【证据，抓到正文】<https://koreader.rocks/user_guide/>
3. **没有公认的“残影估计器”。** 搜索只找到：①计数器规则（每 5–10 次局部刷新后全刷，或每小时一次）；②把残影当“每像素带历史”的玩具模型（O=(1−α)D+αP）；③**分块比较帧差、设灵敏度阈值并用 4 帧滑动窗口平滑**来决定区域是否真的变化（TbEinkSuperFlushTurbo）。作者自己都说真实残影是空间性、状态相关的更复杂。【证据，搜索摘要】<https://docs.waveshare.com/ESP32-Peripheral-Tutorials/Display/E-Paper> ，<https://github.com/jianguyuxing/TbEinkSuperFlushTurbo>
   → 我们已有的“面积×波形权重×温度”预算已经比计数器更进一步；**缺的是按“这次变了多少内容”动态选 DU/GL16/GC16**。【推测】
4. **深色漂移（dark-state drift）。** E Ink 专利写到：典型深色态漂移在约 0.5L* 到 >2L*，**大部分发生在 10–60 秒内**，并把漂移与残影直接关联。【证据，搜索摘要】<https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/10163406> 。这解释了用户“放一会就特别灰”的现象，**但**专利讲的是通电显示期间的漂移，我没有找到资料证明断电后的松弛机制，保持“推测”。
5. **温度。** epdiy 文档：房间温度偏离约 22 °C 较多时，内置波形的灰阶精度会下降，缓解办法是**为该温度重新标定时序曲线**。【证据，抓到正文】<https://epdiy.readthedocs.io/en/latest/tips.html> 。我们波形不能改，所以只能做**软件侧补偿**：低温（<15 °C）多全刷（已有预算权重 ×1.5/×2）。板载实测 24–28 °C，在舒适区内，这块不是眼下的瓶颈。【本地】

### 3.2 建议

| 优先级 | 建议 | 难度 | 改动点 |
| --- | --- | --- | --- |
| **P0** | 含图页面提高清洁强度（同 1.2 P0，不重复计分） | 低 | 见上 |
| **P1** | **按“变化量”选刷新**：对即将推屏的区域按 64×64 瓦片统计 front/back 差异，差异瓦片数少且无灰 → DU；有灰边/大面积变化 → GL16 far-start；超过阈值 → 把预算直接记满触发 GC16。用 4 帧滑动平滑避免抖动 | 中偏高 | `display.c` `update_display_auto` 之前加统计；复用已有 ghost 预算 |
| **P1** | **夜间模式独立的全刷间隔**（KOReader 有同样设计）：黑底下 GL16/DU 行为不同，预算系数单设一档；设置里“整屏刷新”夜间/日间各一项 | 低 | `app_loop.c` `k_cleanup_milli` 按 `ajie_prefs_night()` 取值 |
| **P1** | **静置后自动整理（可选，默认关）**：页面静止 N 秒（建议 45–60 s，对应漂移 10–60 s 的区间）且残影预算 > 阈值时，做一次**不闪**的整屏 GL16 far-start 让灰度“收敛”。必须是用户可开关，且不在用户正在翻页时触发 | 中 | `app_loop.c` 空闲分支 + `display.c` |
| **P2** | 低温软件补偿再细化（<10 °C 时 GC16 之前先多一遍 DU 白） | 中偏高 | 需要冷环境实测，当前没有数据，不建议盲改 |
| **P2** | 屏保/待机画面一律走 GC16 一次（保证“放几天”的画面干净）——已做 | — | 已是现状（锁屏路径） |

---

## 4. 界面设计（墨水屏 UI 最佳实践对照）

### 4.1 调研结论

- **只用纯黑纯白**以获得最高对比与最快刷新；避免大面积深色区域（会加重残影、费电）；动画在墨水屏上有严重限制。【证据，学术论文，搜索摘要】<https://doi.org/10.1145/3772318.3791459>
- **边框优于填充**（减少局部刷新要重绘的面积）、**去掉动画和过渡**（刷新 120–450 ms，动效反而干扰）、不依赖 hover。【证据，开源 e-ink CSS 框架，搜索摘要】<https://github.com/marcomattes/eink-css-ui-framework>
- 细字重在墨水屏上容易消失；翻页优于滚动；状态变化应即时替换内容。【证据，设计指南类来源，质量一般】<https://www.uistyleguide.com/style/e-ink-paper>
- **触控目标尺寸**：Material/Android 建议 ≥48 dp（约 9 mm，推荐 7–10 mm），苹果 44 pt，WCAG 2.2 最低 24 px。【证据】<https://support.google.com/accessibility/android/answer/7101858?hl=en> ，<https://m3.material.io/foundations/designing/structure> 。**没有找到墨水屏专用的触控尺寸研究。**
  - 换算（【推测】）：我们屏约 297 ppi，9 mm ≈ 105 像素；7 mm ≈ 82 像素。

### 4.2 对照我们现状（【本地】抽查，非全量审计）

- 方块风格本来就是“粗描边 + 黑白”，符合；灰线 `AJ_LINE=0x80` 在 DU 下会直接变白（DISPLAY-NOTES §2），**所以夜间/流畅档里的细分隔线可能消失**。
- 夜间模式本质上是“大面积深色”，与论文建议冲突——这是用户明确要的功能，所以要靠**少动、少闪、多清洁**来补偿（见 3.2）。
- 触控目标：首页四入口、按钮高度普遍 >105 px，达标；设置列表行高、阅读工具栏小图标、胶囊筛选的高度需要核对（建议逐页检查 <82 px 的可点区域，不足的扩大命中区而不改外观——Material 也说视觉可以小于命中区）。【推测，需逐页核实】

### 4.3 建议

| 优先级 | 建议 | 难度 | 改动点 |
| --- | --- | --- | --- |
| **P1** | 全局命中区下限：所有可点元素命中区 ≥ 88×88 像素（外观不变，只扩 `ui_rect_hit` 的判定矩形） | 低 | `ui_kit.c` / 各页 hit 数组，统一加一个 `ui_hit_pad()` |
| **P1** | 分隔线统一用黑色实线（避免依赖灰度），在 DU/夜间下才不会消失 | 低 | `ajie_ui.c` `aj_hline` 的 `AJ_LINE` 用法；夜间/二值模式下自动转 `AJ_INK` |
| **P2** | 动画一律默认关（已做，翻页动画默认关）；设置页/选项页切换不加动效 | — | 现状 |

---

## 5. 省电与响应

### 5.1 调研结论

- epdiy：休眠前调用 `epd_deinit()` 把 I2S 与引脚置低功耗，深睡电流可低于 13 µA；部分模块需要隔离 GPIO。【证据，抓到正文】<https://epdiy.readthedocs.io/en/latest/tips.html>
- 面板静止不耗电，常见做法是“唤醒→刷新→睡”的循环；耗电主要取决于唤醒频率、Wi-Fi 在线时长、刷新频率。【证据，搜索摘要，来源质量一般】<https://zbotic.in/waveshare-e-paper-esp32-build-a-low-power-display-project/>
- 触摸中断唤醒、HV 轨时序、CPU 降频：**没有找到可靠一手资料**，保持“推测”。我们自己的审计（OPTIMIZATION-AUDIT B1/B2）已经分析过，且 A12 已做“定时刷新后断 HV 轨”。【本地】

### 5.2 建议

| 优先级 | 建议 | 难度 | 改动点 |
| --- | --- | --- | --- |
| **P1** | **按键事件“先接住”**：刷新期间固件读不到电源键（日志实测事件被读到时已过去 60–250 ms）。给 PMU 事件加一个小队列/或在 `update_display` 前后各轮询一次，且在刷新**前**把已到达的按键记下来 | 低 | `app_loop.c` 呈现前后调用 `read_pico_pmu_take_key_clicks`；`display.c` 推屏前钩子 |
| **P1** | 触摸中断（审计 B1）：只在阅读器空闲时启用，用 GPIO 中断唤醒主循环代替 5 ms 轮询，为后续 DFS/自动浅睡铺路 | 中偏高 | 见审计 B1，**需真机反复验证**，不建议无人在场时改 |
| **P2** | CPU 降频（空闲 80 MHz）：没有证据能确认 PSRAM 120 MHz 配置下安全，列后 | 高 | 先做 B1 |

---

## 6. Top 10（按收益/成本排序）

1. **缩小用面积平均代替最近邻**（封面/插图/漫画，P0）——收益最大、成本半天。
2. **含图页面用更强的清洁刷新**（P0）——几行代码，直接减少“图后残影”。
3. **图片自动色阶**（直方图分位拉伸 + 可选白色阈值，P1）——漫画/扫描图立刻“透亮”。
4. **面板灰阶 LUT**（抖动前映射，P1）——解决 16 级灰“台阶不均”，需要实机灰阶照片。
5. **Bayer / 蓝噪声 A/B 开关**（P1）——文献互相矛盾，必须在这块屏上看。
6. **按字号分档的出字参数**（小字更粗更硬，P1）——对“字迹不清晰”最直接。
7. **按“变化量”选 DU/GL16/GC16**（P1，难度中偏高）——比现有预算更聪明，减少无谓的整屏闪。
8. **夜间模式独立全刷间隔 + 命中区下限 + 黑色分隔线**（P1，三个小项合并做）。
9. **按键事件先接住**（P1）——直接解决电源键“慢一拍”的一部分原因。
10. **静置后不闪整理（可选，默认关）**（P1）——针对“放一会就特别灰”，必须可关、不在操作中触发。

## 7. 明确不建议 / 暂缓的

- 误差扩散抖动用于阅读页（局部刷新不稳定，见 1.1）。
- 改波形表、自己标定温度曲线（保修限制）。
- 亚像素文字渲染（物理上不适用）。
- CPU 降频、断电后松弛的“硬补偿”（没有证据，不要盲改）。

## 8. 来源索引

- 抖动：<https://peterme.net/building-an-epaper-laptop-dithering.html> ，<https://www.plotcaster.com/learn/dithering-algorithms-compared/> ，<https://www.plotcaster.com/learn/blue-noise-dithering/> ，<https://welshrich.itch.io/by-safe-hand/devlog/1791439/why-my-game-uses-the-dither-that-looks-worst-in-a-screenshot> ，<https://en.wikipedia.org/wiki/Floyd%E2%80%93Steinberg_dithering>
- 16 级灰设计：<https://github.com/bsikar/ra8-firmware/issues/475> ，<https://github.com/bsikar/ra8-firmware/issues/479>
- KOReader：<https://koreader.rocks/user_guide/> ，<https://futurion.blog/koreader-settings-for-manga-and-comics-cbz-files-right-to-left-page-turns-and-contrast-on-e-ink/> ，<https://github.com/koreader/koreader/discussions/11133>
- KCC：<https://github.com/ciromattia/kcc> ，<https://github.com/kato-megumi/Kindle-Comic-Converter/blob/master/README.md> ，<https://www.mobileread.com/forums/showthread.php?t=207461&page=85>
- 文字渲染：<http://freetype.org/freetype2/docs/reference/ft2-properties.html> ，<https://nikramakrishnan.github.io/freetype-web-jekyll/docs/text-rendering-general.html> ，<https://github.com/Free-Ink/freeink-sdk/pull/111>
- 刷新/Regal/残影：<https://goodereader.com/blog/e-paper/e-ink-waveforms-are-a-closely-guarded-secret> ，<https://docs.waveshare.com/ESP32-Peripheral-Tutorials/Display/E-Paper> ，<https://github.com/jianguyuxing/TbEinkSuperFlushTurbo> ，<https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/10163406> ，<https://epdiy.readthedocs.io/en/latest/tips.html>
- 灰阶/波形：<https://www.waveshare.net/w/upload/c/c4/E-paper-mode-declaration.pdf> ，<https://github.com/Modos-Labs/Glider>
- UI：<https://doi.org/10.1145/3772318.3791459> ，<https://github.com/marcomattes/eink-css-ui-framework> ，<https://www.uistyleguide.com/style/e-ink-paper> ，<https://support.google.com/accessibility/android/answer/7101858?hl=en> ，<https://m3.material.io/foundations/designing/structure>
- 省电：<https://zbotic.in/waveshare-e-paper-esp32-build-a-low-power-display-project/>

## 9. 已知缺口

- 没有找到 E Ink 官方 Regal/Carta 白皮书；Regal 内部细节只能靠推断。
- 没有找到墨水屏专用触控目标尺寸研究。
- 没有找到“断电后灰度松弛”的一手资料；专利只讲通电显示期间的深色漂移。
- 没有能直接对比“Bayer vs 蓝噪声”在 16 级灰面板上的实拍图；两篇来源结论相反，需实机 A/B。
- KOReader 的“字重”是否用 FreeType stem darkening 实现，我没有查源码确认。

## 已实现：图片显示质量（P0/P1 图片部分）

| 项目 | 做法 | 位置 |
|---|---|---|
| 面积平均缩图 | 缩小时每个输出像素取其覆盖的源像素平均（整数运算，按行流式喂入，不需要整幅缓冲）。JPEG 先用 tjpgd 的 1/2·1/4·1/8 DCT 缩放粗缩，剩下 <2 倍的部分再面积平均；MCU 行拼成条带后喂入。PNG 逐行还原后喂入；stb 兜底路径同样。放大或尺寸相同仍走最近邻/整行拷贝。封面、正文插图、漫画整页与放大块（含裁剪区域）、相册/相框都走这里。主机实测（`book_image.c` 配 ASAN）：细线图缩小后均值与真值一致（221.5 vs 221.6），最近邻版本出现纯黑纯白的混叠点。 | `main/book/book_image.c` `boxacc_*` |
| 自动色阶 | 解码出口按直方图 0.5% / 99.5% 分位拉伸黑白点；已是满量程（≤8 与 ≥247）的图不动；近乎纯色（跨度 <32）不动。漫画再把 ≥232 的推成纯白（去扫描底色）。整页解码时重算 LUT 并记住，同一页的放大块沿用，块与块亮度一致。设置 → 图片 → “图片自动色阶”，默认开。 | `book_image.c` `autolevel_apply`，`ajie_prefs` `imglvl` |
| 灰阶曲线 | 抖动前 8 位灰度过 `v' = 255·(v/255)^g`，档位：不调整 / 1.2（默认）/ 1.4 / 0.85 / 1.7。`aj_blit_gray`、正文插图、漫画误差扩散都走它。 | `ajie_ui.c` `aj_img_map`，`imggam` |
| 抖动矩阵 A/B | 有序 4×4 Bayer（默认，与旧版逐位一致）/ 有序 8×8 Bayer / 64×64 蓝噪声（`tools/gen_bluenoise.py` 用 void-and-cluster 生成，固定随机种子可复现，块均值方差比白噪声低约 12 倍）。全部是逐像素独立的有序抖动，局部刷新稳定；阅读页文字不做误差扩散。漫画整页仍用它自己的 Floyd–Steinberg（整页一次推屏，不受局部刷新影响），但同样过灰阶曲线。 | `ajie_ui.c` `aj_blit_gray`，`imgdth` |
| 含图页更强清洁 | `display_note_image_page(area_milli)`：下一次较大面积的非 GC16 推屏额外记账（满屏图 +1500 残影毫单位，约是一页文字的 2 倍），让预算更早触发整屏 GC16；GC16 清零。已接入：书架封面墙（3×2 封面 370、其他视图 250）、漫画整页与放大块、相册、文件预览、正文插图（`aj_rx_blit_image`）。 | `display.c`，各绘制入口 |

### 怎么拍灰阶条来校准“灰阶曲线”

1. 在 TF 卡放一张 16 级（0、17、34 … 255）等间距的灰阶条图（横向 16 个色块即可，自己用任何绘图软件做），文件放进相册文件夹。
2. 设置 → 图片 → 灰阶曲线选“不调整”，设置 → 图片 → 图片抖动选“有序 4×4”，相册里打开这张图（色块够大时抖动不会干扰）。
3. 在均匀光源下正对屏幕拍一张，不要开闪光灯；用任何看图软件取每个色块的亮度。
4. 如果中间几级之间的亮度差明显不均匀（例如中灰段挤在一起或高光段发糊），改选“轻微加深”（g=1.2）或“加深”（g=1.4）；如果整体偏暗，选“提亮”（g=0.85）。选完重拍对比，使 16 个色块的亮度台阶尽量等距。
5. 本档位只是 5 个固定曲线；如果以后要做精确的逐级 LUT，把拍到的 16 个亮度值发给我，可以生成一张 256 项 LUT 放进 `ajie_ui.c` 的 `gray_lut_build()`。

> 局限：我们没有这块屏的灰阶实拍数据，默认的 g=1.2 只是文献里 1.0–1.4 范围内的保守取值，不是实测结果。


## 已实现：显示（P1 刷新部分）

- **按变化量选刷新（P1-7）**：`update_display_page_smart`，见 DISPLAY-NOTES §15.2。实现与建议的差别：没有做 64×64 瓦片和 4 帧滑动平滑，而是用 32 位字做变化统计和外接矩形（成本低、够用），仍复用已有的残影预算；平滑窗口留作后续。
- **静置后整理（P1，默认关）**：`display_settle`，见 §15.3。
- **灰阶条校准**：设备端校准页，见 §15.4。
- **日志检查**：`tools/display_log_report.py`，见 §15.6。
