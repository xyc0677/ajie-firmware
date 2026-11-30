# AJie 显示原理与刷新调度笔记

> 2026-11-29。对象：小纸 Pico（ESP32-S3、4.7 寸 684×1216 16 级灰 E0470、epdiy、SY7636A、CST836U）。
> 来源凡是网页都附了链接；标“（未核实）”的是常识或推断，没找到一手出处。
> 第 7–9 节记录本次改了什么、怎么量、真机要验证什么。

---

## 1. 电泳屏怎么驱动

- **有源矩阵**：每个像素背后有一个 TFT 开关。门驱动（gate driver）每次选通一行，源驱动（source driver）同时给这一行所有像素加电压。整屏这样逐行扫一遍叫一帧，帧频通常 50–120 Hz。和 LCD 不同，墨粒推到位之后就保持住，不需要持续刷新。https://github.com/Modos-Labs/Glider
- **电压**：源极给 +15 V、−15 V 或 0 V，VCOM 约 −1.5 V。每像素每帧用 2 bit 表示要做的动作：保持、压黑、擦白（另有高阻）。正压把粒子推向白，负压推向黑。同上
  - 本项目 `e0470_phase_action()` 里的 0/1/2 正是这三种动作。
- **灰阶从哪来**：同样的电压多推几帧或少推几帧，粒子停在不同位置，就得到不同的灰。所以一个**波形（waveform）**就是一张查找表，按“第几帧 × 原灰度 × 目标灰度 × 温度档”给出这一帧该怎么推。https://github.com/Modos-Labs/Glider
  - 本项目 GC16 有 36 相，GL16 有 37 相，DU 有 20 相；帧周期 11.09 ms，所以分别约 400、410、222 ms（`e0470_epaper_waveform.h`）。
- **温度补偿**：墨粒在冷天迁移得慢，厂商波形因此按温度分档，epdiy 按传入的温度挑档。以 epdiy 自带的 ED047TC2 为例，它有 14 个温度区间，DU 在最冷档 25 帧、最热档 15 帧。https://raw.githubusercontent.com/vroland/epdiy/main/src/waveforms/epdiy_ED047TC2.h
  - epdiy 文档也提醒，偏离约 22 °C 时灰阶会不准。https://epdiy.readthedocs.io/en/latest/tips.html
  - **本项目**：E0470 只有一个 0–50 °C 档（`e0470_epaper_waveform.c`）。以前 `display.c` 一律传 25。
- **直流平衡（DC balance）**：一个像素长期累积的净电荷应当为零。
  - 不平衡会产生极化回弹（kickback）：压黑之后回退成深灰。它还会留下残余电压，表现为残影，长期会缩短面板寿命。https://patents.google.com/patent/US11935495 ，https://patents.google.com/patent/US7952557
  - DU、A2 这类快速波形为了快，在单次转换里通常做不到平衡，所以要靠定期的全刷（GC16）“还账”（未核实具体厂商实现）。
- **残影（ghosting）的成因**：转换结果依赖像素的历史，包括之前的光学状态和停留时间（dwell time）；还依赖温度和残余电荷。波形不可能对所有历史都完美，于是留下淡淡的前一幅图。https://patents.google.com/patent/US9171508
  - 差分刷只驱动变了的像素，没变的像素误差会一直累积，所以隔一段时间需要一次全像素的 GC16 来清零。

## 2. 刷新模式

FBInk 的 `fbink.h` 给了 Kindle/Kobo 各模式的标称耗时。https://raw.githubusercontent.com/NiLuJe/FBInk/master/fbink.h

| 模式 | 适用转换 | 耗时 | 用途与代价 |
| --- | --- | --- | --- |
| INIT | 任意→白 | 长 | 开机清屏，闪多次；epdiy 用 `epd_clear()` 代替 |
| GC16 | 任意→任意 16 级 | 约 450 ms | 全像素先黑后白再到目标，闪一下；保真最高、残影最少，用作“还账”全刷 |
| GL16 | 白底→任意 | 约 450 ms | 不闪，适合白底文字；会慢慢积累灰底 |
| GLR16 / REAGL | 白底→任意 | 约 450 ms | GL16 加主机端算法（Regal），残影和闪烁都少；Kindle Paperwhite 2 起用于翻页 |
| GLD16 / REAGLD | 白底→任意 | 约 450 ms | 残影减得更多，闪烁减得少一点 |
| DU | 任意→黑/白 | 约 260 ms | 不闪、快，只有黑白两级；有轻微残影 |
| GC4 / DU4 | 任意→4 级 | 约 290 ms | DU4 不闪 |
| A2 | 黑白→黑白 | 约 120 ms | 最快，用于笔迹、键盘和滚动；残影重，DC 不平衡 |

另外几点：

- Glider 的说法是 GL16、GLR16、GLD16 的波形本身相同，REGAL 的效果全靠主机端处理。https://github.com/Modos-Labs/Glider
- **AUTO 模式**：i.MX EPDC 先用 PxP 对更新区算直方图，只有黑白就用 DU，有灰就用 GC4 / GC8 / GC16。https://coral.googlesource.com/linux-imx/+/27bb6b1851294273e2573c67b5c73b61092b8200/drivers/video/fbdev/mxc/mxc_epdc_fb.c
  - FBInk 也提到，很老的 Kobo 只靠 AUTO、DU、GC16 三种模式。
  - **本项目的“自动波形”就是照这个思路做的（§7.2）。**
- **epdiy** 只有 DU、GC16、GL16 三种模式，没有 A2 / DU4。https://epdiy.readthedocs.io/en/latest/api.html
- **本项目的 DU 是“阈值 DU”**：目标 0–7 一律推黑，8–15 一律推白（`e0470_epaper_waveform.h`）。
  - 所以 DU 刷抗锯齿字时，灰边会被硬切成锯齿。
  - 灰线 `AJ_LINE = 0x80`（灰 8）在 DU 下会直接变白消失。

## 3. 各家阅读器怎么调度刷新

- **KOReader**（`uimanager.lua`）：
  - 刷新类型有 `full / partial / ui / flashui / flashpartial / fast(DU) / a2`。
  - 重叠或贴边的刷新矩形会合并，按优先级取更强的那种。
  - `DEFAULT_FULL_REFRESH_COUNT = 6`：每 6 次 partial 之后，下一次升为 full。阅读页升成 GC16，UI 升成 flashui。
  - 来源：https://raw.githubusercontent.com/koreader/koreader/master/frontend/ui/uimanager.lua
- **KOReader 的模式映射**（`framebuffer_mxcfb.lua`）：
  - full → GC16。
  - partial：Kindle 有 REAGL 的机型用 REAGL，没有的用 GL16_FAST；Kobo 用 AUTO 或 REAGLD。
  - ui → AUTO / GC16_FAST，fast → DU，a2 → A2。
  - 来源：https://raw.githubusercontent.com/koreader/koreader-base/master/ffi/framebuffer_mxcfb.lua
  - 另有“章节边界总是全刷”的选项。https://git.blob42.xyz/Archives/koreader/commits/tag/v2020.10.1/frontend?page=3
- **Kindle**：设置里有“页面刷新”开关，打开后每页全刷；关掉也会偶尔全刷，多在章节开头。https://blog.the-ebook-reader.com/?p=17372
  - 2013 年 Carta + Regal 推出后，报道称全刷间隔从约 6 页拉长到约 100 页。https://fortune.com/2013/09/04/the-best-e-reader-is-about-to-get-even-better/
- **Kobo**：可设每 1–6 页全刷一次。https://www.manualslib.com/manual/689163/Kobo-Ereader.html?page=17
- **Boox**（BSR）有四档：HD（阅读，最清楚）、Balanced、Fast（滚动和网页，有轻微残影）、Ultrafast（视频，几乎不全刷）。https://shop.boox.com/blogs/news/boox-super-refresh-bsr-technology
- **合并与碰撞**（i.MX EPDC）：
  - 矩形重叠才合并；模式不同就取 FULL，波形不同就取 AUTO。
  - 被碰撞后重新提交的更新一律用 AUTO。
  - 来源：https://lkml.iu.edu/hypermail/linux/kernel/2202.0/05533.html
- **共同点**：
  - 文字页用不闪的 GL16 / REAGL。
  - 交互高亮和键盘用 DU / A2。
  - 每隔 N 页或在章节边界做一次 GC16，次数可配。
- **本项目**：epdiy 是同步、单区域的，没有硬件合并，也不能多 LUT 并发。

## 4. epdiy 高层差分机制

- `epd_hl_init` 在 PSRAM 里分配 front、back 两块 4bpp 缓冲，外加两倍大小的差分缓冲。https://raw.githubusercontent.com/vroland/epdiy/main/src/epd_highlevel.h
- **`epd_hl_update_area` 的流程**（`components/epdiy/src/highlevel.c`）：
  1. 在给定区域内比较 front 和 back，生成差分图以及 `dirty_lines` 和 `dirty_columns`。
  2. 没有差异就直接返回。
  3. 有差异时，把绘制区域改回整屏（源码注释 `FIXME: use crop information`）。
  4. `epd_draw_base` 逐帧扫描，只驱动脏行。
  5. 画完把脏行从 front 拷进 back。
- **full-pixel**（`*_full`）：区域内的每一行、每一列都按“没变化”也过一遍 LUT。
  - GL16 的“白底补 1 帧白推”要靠它才能打到；GC16 清残影也必须用全像素。
- **限制**：
  - 门驱动仍要逐行步进，跳过的行只是更快（CKV 1 µs/100 µs，写行是 5 µs/200 µs）。https://essentialscrap.com/eink/waveforms.html
  - 本项目的帧周期锁在波形标定的 11.09 ms 上，所以局部刷新和整屏刷新一样长（审计 B11）。
  - 列方向不能局部跳过。

## 5. 抗锯齿文字在墨水屏上

- **为什么会发虚**：
  - stb_truetype 输出的是 8 位覆盖率。16 级灰在这块屏上实际约 11 级可分辨（`e0470_epaper_waveform.h`）。
  - 低覆盖率的“绒边”被映射成浅灰，在反射式屏幕上看就是一圈虚边；面板的灰阶响应又不是线性的（未核实具体曲线）。
  - 中间灰的转换最容易留下残影（未核实）。
  - 旧实现一律 `ink = c^0.6`：伽马小于 1，把绒边**抬得更深**。量化时又向背景截断，整体偏浅一级。
- **常见做法**：
  - **对比度 / 伽马**：KOReader 的“Contrast”就是 `font_gamma`，范围 0.8–15，默认 1.0。https://raw.githubusercontent.com/koreader/koreader/master/frontend/ui/data/creoptions.lua
  - **加粗**：KOReader 的 Font Weight 是 −1…+3，非整数档靠合成；Kindle 2017 年加了 5 级加粗；Kobo 有 Weight / Sharpness 滑块。https://blog.the-ebook-reader.com/2017/10/12/kindle-software-update-arrives-with-new-bold-and-font-settings/ ，https://blog.the-ebook-reader.com/?p=13214
  - **Hinting**：KOReader 默认 auto hinting。stb_truetype 不做 hinting，所以只能靠曲线和加粗补救。
  - **亚像素渲染**：墨水屏没有 RGB 子像素，这条路走不通（未核实一手出处，属物理常识）。
  - **二值化或抖动**：A2 / DU 刷新时，i.MX 会把 Y8 抖动成 Y1。https://raw.githubusercontent.com/NiLuJe/FBInk/master/fbink.h
    - UI 文字要走 DU 快刷，就应该事先二值化，否则 DU 会把灰边硬切成锯齿。

## 6. 触摸到上屏的延迟链

- 整条链路是：触摸芯片报点 → 主机读 I2C → 手势识别 → 页面 render → 差分 → 波形推屏 → 粒子到位。
- 波形时长占大头：DU 约 220 ms，GL16 约 410 ms，GC16 约 400 ms。
- 渲染其次：审计 A8 估每页 30–100 ms，已由 A8/B3 的快速绘制优化。
- 轮询最多带来 5 ms。
- 降低延迟的思路有三种：区域更新、对未完成的驱动“提前改目标”、先二值快刷再灰阶。https://github.com/Modos-Labs/Glider
  - “先二值、停手后再灰阶”正是旧“流畅”档的做法，代价是屏幕变两次。
- 笔迹延迟：reMarkable Paper Pro 宣称 12 ms，这是叠加层快速路径，不代表整页刷新。https://www.engadget.com/best-e-ink-tablet-130037939.html
- epdiy 推屏是**同步**的：主任务被阻塞 220–450 ms，期间不读触摸。
  - CST836U 只报告当前状态，所以一次完整落在推屏期间的快速轻点（按下加抬起不到 0.4 s）可能被漏掉（推断，待真机确认）。

---

## 7. 本次改动（对照上面结论）

### 7.1 字体清晰度（用户：“字体有点模糊”）

**文件**：`main/font/ttf_font.c/.h`、`main/ajie_prefs.c/.h`、`main/apps/app_ajie_settings.c`、`main/app/app_loop.c`

**每槽出字参数** `ttf_tone_t {lo, hi, gamma, embolden, threshold, bw}`：

- 色调曲线：`ink = clamp((c'−lo)/(hi−lo))^gamma`。低于 lo 的绒边直接白，高于 hi 直接满墨，只有中间段是灰。
- 量化到 16 级时四舍五入；每次绘制调用预先算好 256 项“覆盖率 → 像素值”表，贴字时不再逐像素做除法。
- 加粗：光栅化时做 0–0.6 px 的分数膨胀，`c' = c + d·max(四邻)`，和 FreeType 的位图加粗同类。字形四周多留 1 px；加粗档进入字形缓存键（`glyph_entry_t.bold`），切换后不会命中旧缓存。
- 二值：覆盖率 ≥ 阈值才落前景色。

**预设**（`k_tone_preset`）：

| 档 | lo | hi | γ | 加粗 | 阈值 |
| --- | --- | --- | --- | --- | --- |
| 柔和 | 0 | 250 | 0.72 | 0 | 128 |
| 标准 | 24 | 230 | 0.80 | 0 | 120 |
| 锐利（默认） | 56 | 176 | 1.00 | 0.22 px | 112 |
| 纯黑白 | — | — | — | 0.25 px | 112 |

**设置**：在“设置 → 显示”加了“文字清晰度”，走 `pickable / opt_*` 选项页，NVS 键是 `ajie/txt_clr`，默认“锐利”。

- 界面槽每次呈现前同步（`sync_text_mode`）。
- 流畅档下界面字固定用纯黑白，这样 DU 一步到位，fb 和屏上一致。
- 阅读槽只在设置改变时跟随（开机第一次也会跟随），阅读器可以临时覆盖。

**度量**：主机预览 `tools/ttf_tone_preview/run.sh`，编译的是真实的 `ttf_font.c`，内置字体按字重 400 出字。三列指标的含义：

- gray%：着墨像素里中间灰所占比例。
- flip%：着墨像素里，GL16 结果和阈值 DU 结果相差 ≥5 级的比例，代表“两段式”时会变多少。
- mass：墨量相对旧曲线的比值。

| 字号 | 旧 c^0.6 gray% / flip% | 锐利 gray% / flip% / mass | 纯黑白 mass |
| --- | --- | --- | --- |
| 24 | 67.6 / 28.9 | 41.2 / 17.6 / 1.07 | 1.15 |
| 28 | 61.7 / 25.5 | 36.4 / 15.4 / 1.07 | 1.13 |
| 32 | 57.5 / 23.4 | 33.4 / 14.3 / 1.06 | 1.12 |
| 40 | 49.5 / 20.7 | 29.8 / 12.9 / 1.05 | 1.10 |

结论：

- 锐利档把灰边像素减少约 40%，DU 和 GL16 之间的差异减少约 40%，字重只增加 6–7%。
- 纯黑白比旧曲线重 10–15%，小字不会断笔（以 `build_disp/ttf-tone-preview/tone_zoom24.png` 的 4× 局部为准）。
- 预览图：`tone_gl16.png`、`tone_du.png`、`tone_zoom24.png`、`tone_gl16_bold.png`。

### 7.2 系统刷新调度（`main/app/app_loop.c` 的 `app_present`、`main/display.c`）

**自动波形**（`update_display_auto` / `update_display_area_auto`）：

- 按 32 位字扫描 front/back，找“变了且目标是中间灰”的像素：没有就用 DU，有就用 GL16。
- 两种情况都一步到位。这就是 i.MX EPDC 的 AUTO 思路。
- 找到第一个灰变化就停；整屏扫一遍估计 5–10 ms。

**去掉“两段式”**：删掉了流畅档“DU 先刷、停手 1 秒后对累计区域补 GL16”的 settle 机制。

**三档的新语义**：

| 档 | 页面级（切页 / 整页重画） | 页内局部（AREA） | 何时 GC16 |
| --- | --- | --- | --- |
| 清晰 | FULL 一律 GC16，PAGE 用 GL16 | 自动波形 | FULL 时；残影 ≥4 屏时的下一次页面级 |
| 柔和 | GL16，不闪 | 自动波形 | 残影 ≥8 屏时的下一次页面级 |
| 流畅 | 自动波形（界面字纯黑白，所以大部分只有黑白变化，走 DU） | 自动波形 | 残影 ≥6 屏时的下一次页面级 |

- 局部刷新以前固定用 DU，会把灰推成黑白留在屏上；现在有灰就用 GL16。

**残影预算**：

- 以前的规则是“满 14 次差分就升 GC16”，不看面积：秒表每秒刷一小格，每 14 秒就闪一次。
- 现在按“面积 × 权重”累计，单位是整屏：DU 1.0、跟随 DU 0.5、GL16 0.25。整屏 GC16 清零，局部 GC16 按面积扣除。
- 低于 15 °C 时权重 ×1.5，低于 8 °C 时 ×2。
- 主循环只在页面级刷新时用 `display_cleanup_due()` 换成 GC16，和 KOReader “每 6 次 partial 全刷一次”同理，只是 N 按面积算。
- 单次推屏只有在残影超过 3 倍预算时才会被强制升级，用来兜底那些一直不切页的页面。阅读器阅读时仍然关掉强制升级。

**温度**：

- 每次上电后从 `sy7636a_last()` 取缓存的温度（不额外走 I2C），夹到 0–50 °C，传给所有 `epd_hl_update_*`。读不到时用 25 °C。
- 低温时改用未裁剪的 48 相 GC16（`DISPLAY_COLD_FULL_GC16`），默认关，需要冷箱实测后再开。

**度量**：

- 性能页（ajie_perf）的 mode 列会出现 `AUTO/DU`、`AUTO/GL16`，能看出自动波形实际选了哪种。
- 统计“交互 → 上屏”：同一操作在流畅档的推屏耗时，DU 约 220 ms，GL16 约 410 ms；旧流畅档是 DU 加 1 s 后的 GL16，共两次。
- `display_ghost_milli()` 可以接到诊断页，用来看清屏节奏。
- 主机测试：`tools/run_display_host_test.sh` 已扩展，覆盖自动波形的选择和残影预算。

### 7.3 触摸延迟（审计 B1）

- 编译开关 `APP_LOOP_TOUCH_IRQ`（`app_loop.c`），**默认 0**，行为和以前完全一样。
- 改成 1 后的流程：
  1. GPIO43 下降沿触发 ISR，给出二值信号量。这里不用任务通知：通知数组只有 1 项（`CONFIG_FREERTOS_TASK_NOTIFICATION_ARRAY_ENTRIES=1`），主任务上的其他等待（例如节拍器的 `ulTaskNotifyTake`）会被误唤醒。
  2. 下面这些情况下主循环仍按 5 ms 一轮：手指按着、长按计时中、边缘手势中、菜单反馈待整理、当前页有 on_tick。
  3. 否则最多睡 50 ms，不会睡过 HV 轨的断电时刻；触摸中断会立即唤醒它。
  4. 空闲时只在 INT 为低、收到下降沿，或每 100 ms 兜底一次时才读 I2C。
- 预计收益：空闲页的 I2C 事务从每秒 200 次降到约 10 次，为审计 B2（开 PM）铺路；首个触点最多早 5 ms。
- 两种配置都编译通过（打开开关时也试编过一次）。

### 7.4 渲染与推屏并行（评估，没有实现）

- epdiy 的 `epd_draw_base` 在调用任务里同步等待，渲染线程在 epdiy 内部。推屏结束时它会把 front 的脏行拷进 back，所以推屏期间不能改 front_fb。
- 要做到“推屏时画下一帧”，需要：
  - 第三块 415 KB 的帧缓冲做快照；
  - 一个独立的推屏任务和队列；
  - 让所有约 60 处直接调用 `update_display_*` 的页面从“同步返回错误码”改成异步（`guard_draw_result` 的欠载重刷也依赖同步语义）；
  - 处理重叠更新的合并和碰撞（参照 i.MX EPDC 的规则）。
- 这项风险高、牵涉面大，建议作为独立项目，先做“推屏期间在 epdiy 的行回调里顺带采样触摸、记下按下 / 抬起边沿”。这样至少不会漏掉快速轻点；改动只在 display/app_loop，属于低风险的下一步。

### 7.5 其他

- **字形贴图去掉逐像素除法**：混色表每次调用算一次。字形绘制仍然逐像素走 `epd_draw_pixel`，审计 B3 的预旋转加 4bpp 缓存留给后续。
- `display_rails_deadline_ms()`：供主循环计算等待时长。
- `APP_GC16_EVERY` 标成废弃，不再读取。
- **没做**：
  - 改波形表：保修条款禁止改。
  - epdiy 跳行加速（审计 B11）：属于框架项目。
  - 菜单按下反馈的 DU→GL16 整理：菜单现在实际不会打开，`request_menu` 会转成回首页，所以保持原样。

## 8. 需要真机验证

1. **文字清晰度**：设置 → 显示 → 文字清晰度，四档各看一遍：
   - 首页、设置、书架、阅读正文（字号 36–56）。
   - 锐利是否比旧版明显“实”；纯黑白在 24 px 小字下是否断笔或粘连。
   - 流畅档下行内是否显示“纯黑白（流畅档）”。
2. **流畅档**：在设置页翻页、开关切换，确认屏幕只变一次（没有约 1 秒后再变一次）。
   - 性能页的 mode 列应以 `AUTO/DU` 为主；切到有封面、灰线的页时应是 `AUTO/GL16`。
3. **残影预算**：在流畅档连续操作，确认约 6 屏后在一次切页时闪一次 GC16；秒表、计时器页不应再每 14 秒闪一次。
4. **温度**：日志 `SY7636A rails ready … temperature=` 和实际环境比对；冰箱 5 °C 放 30 分钟，确认清屏更勤、灰底不累积。
5. **触摸中断**（改 `APP_LOOP_TOUCH_IRQ 1` 再编译）：
   - 用示波器或逻辑分析仪看 GPIO43：按住期间是持续低电平还是每帧一个脉冲。
   - 轻点、滑动、长按 500 ms、双指、边缘下拉 / 上滑、游戏页（有 on_tick）、木鱼、键盘输入是否都正常。
   - 空闲 1 分钟内 I2C 事务数（读日志或逻辑分析仪）。
   - 锁屏和浅睡唤醒后中断是否仍然生效（`sleep.c` 用的是 GPIO41，不应冲突）。
6. **冷屏 48 相 GC16**（`DISPLAY_COLD_FULL_GC16 1`）：在冷箱里比较残影，决定是否默认打开。

---

## 9. rd4：阅读器翻页提速、二值字锯齿、残影（2026-11-29）

### 9.1 翻页动画提速（`app_book.c`）

- 真机：跟随 DU 每帧推屏 66–86 ms，完整 DU 落定约 269 ms，GL16 约 430 ms；推屏时长与面积无关，只能靠少推帧省时间。
- 新增“仿真翻页·快”（默认）：点按只推卷起 30%、65% 两个关键帧，随后直接落定（落定就是最后一帧，新页一次到位）。预计清晰文字约 420–450 ms；落定是 GL16/GC16 时只留 50% 一帧，约 0.52 s。拖动抬手：剩余 > 40% 才补一帧（55% 处）。拖动取消：卷过 35% 才补一帧。
- “仿真翻页·标准”保留原 8 帧。设置面板“翻页动画”一行三档：关 / 仿真翻页·快 / 仿真翻页·标准（NVS 键仍是 `ajread/an4`，旧值 1 落到“快”）。
- 手指按下时就把屏上帧拷成卷页旧页（日志 `reader time press prewarm`），任何非翻页呈现都会作废它。
- 连续快翻：650 ms 规则改为从“输入处理时刻”量到上次落定结束，日志 `reader time turn ... rapid= gap=`。

### 9.2 二值字锯齿（`tools/ttf_bw_preview`）

- 方法：同一段中英文，32/40/48 px，两种字体（ChillDuanSansVF、Shippori Mincho），对比灰阶参照、现行二值（0.25 px 加粗 + 阈值 112）、4× 超采样后面积阈值、4× 几何膨胀、自适应阈值、加粗/阈值组合、边缘抖动。指标：两边都做 σ=0.9 px 高斯模糊后与精确覆盖率比 RMSE。
- 结论：
  - stb_truetype 的覆盖率本来就是精确面积，4× 超采样后再阈值与 1× 几乎相同（误差差 < 0.5）。
  - 现行二值比真实轮廓重约 38%，字发胖、台阶更显，误差约 20；改成 0.10 px 加粗 + 阈值 144 后墨量约 1.02，误差约 11，细笔画仍连通。几何膨胀、自适应阈值、抖动都不如“调准字重”。
  - 灰阶参照误差只有 4–5。二值的台阶是 297 ppi 下的物理极限，去不掉。
- 决定：阅读默认改为“灰阶平滑”（一步 GL16，同 KOReader）；“清晰文字”保留，改用阅读专用参数（`k_crisp_tone`，不影响系统界面的“纯黑白”）。

### 9.3 残影（主机推演：rd4 的 wfdump / ghostsim）

- 波形表推演：0→15 完整 DU 推白 18 相、跟随 DU 只有 8 相；15→0 是 18 对 7；GL16 15→15 只补 1 相白推，DU 15→15 不推。
- 问题：跟随 DU 之后 back_fb 记为白、屏上实际是浅灰的像素，下一次“白→白”不会被驱动。来源有卷页背面/阴影、工具栏格子按下又抬起、加载提示、页脚跟随 DU。0.10.0 只对清晰文字的卷页落定做了反推，灰阶平滑和有插图的页直接 GL16，推演后残留约 5.5 万像素（误差最大 0.44）。
- 修复：记“欠驱动账”（`s_follow_dirty`）。凡推过跟随 DU 就记一笔；下一次整屏的完整推（落定、收起工具栏/面板、开书首帧）之前，把 back_fb 的纯白目标改成黑、纯黑目标改成白，灰保持，然后推整屏。推演后残留为 0。GC16 整屏刷会清账；极速档的落定仍是跟随 DU，所以账不清。
- 清晰文字连续 DU：DU 推白、压黑都是满程 18 相，和 GC16 的 17 相同量级，没有欠驱动。剩下的是停留时间、直流历史造成的残影，所以整屏刷新间隔仍保持每 6 页。

### 9.4 需要真机验证

1. 快速档点按翻页的 `reader time turn curl speed=fast ... visible=` 是否 ≤ 450 ms（清晰文字），灰阶平滑约 520 ms。
2. 灰阶平滑下连续翻 20 页、开关工具栏和设置面板 10 次，正文是否干净；落定时有没有可见的“多推一下”。
3. 清晰文字新参数在 36 px 下细笔画是否断、是否比旧版更细。
4. 卷页 30%/65% 两帧是否还像翻书；不像就改 `k_curl_keys_fast`。

---

## 10. rd5：连续 DU 上限与锐利档收紧（2026-11-29）

- **连续 DU 上限**（`display.c`）：单独数“自上次整屏 GL16/GC16 以来的 DU 次数”（DU 记 2，跟随 DU 记 1）。软上限 24：`display_cleanup_due()` 变 true，页面级刷新换 GC16；硬上限 64：允许自动升级时，这一次 DU 换成整屏 GL16（不闪、一次到位）并把计数减半。整屏 GC16 清零。可用 `display_set_du_streak_limits(soft, hard)` 调，0 = 不限；编译宏 `DISPLAY_DU_STREAK_SOFT/HARD`。日志 `promote DU to GL16: du streak N`。
- **锐利档**：lo 48→56、hi 200→176、γ 0.90→1.00、加粗 0.20→0.22 px。主机预览（24 px）灰边像素 41%→33.5%，GL16 与阈值 DU 的差 17.6%→14.0%，墨量 1.07→1.11（相对旧曲线）。
- **没改**：HV 轨保持时间。从性能页看上电只有几十毫秒（首个整屏 GC16 推屏 398 ms，接近波形标称 400 ms），延长保持时间省不下多少，却多耗电。

## 11. 滑动翻页与工具栏变淡（2026-11-29）

**调研结论**（网上公开资料很少，能确认的只有这些）：墨水屏阅读器没有“流畅动画”的通行做法。Onyx/Boox 文档把 DU 写成 ~120 ms 的纯黑白快刷、A2 更快但会累积残影，文档建议页间用 GC 清残影但“慢且闪”；Sony 画笔管线是“动的时候 DU，抬手一次 GC16 局部”；KOReader/Kobo 的翻页动画只是硬件/驱动开关，社区对 Boox 的翻页动画评价是“卡、留页面涂抹”。kiikoread、CrossMux 的源码里没有横向滑动。所以别人的共同点只有三条，AJie 照做：①过程帧用最快的纯黑白波形（这里是跟随 DU 8 相），帧数越少越好；②过程帧只做黑白，不要灰阶；③最后一帧用正常刷新方式一次落定（并按欠驱动账反推）。
**实现**：`aj_slide_frame`（ajie_reader_curl.c）把旧页与新页首尾相接成一条带子，按进度整体平移一个屏宽，每个原生行一次 memcpy，不画任何纸张阴影。与卷页共用关键帧管线（`curl_push` / `curl_play_keys` / `land`）。推屏时长与面积无关，所以滑动每帧必然整屏，省时间只能少推帧：快速档只推一个 45% 关键帧（落定慢时 55%）再落定；标准档共 4 帧。跟手拖动：内容 1:1 跟着手指，拖满一屏宽翻完，每 7% 进度推一帧。设置 `ajread/an5`：0 关 1 滑动·快（默认）2 滑动·标准 3 仿真·快 4 仿真·标准（旧键 an4 不沿用）。
**工具栏变淡的根因**：灰阶平滑（默认）页上的正文字是抗锯齿灰阶；工具栏出现原来整屏推一次跟随 DU，而 DU 只有黑白两态，会把灰度 ≥ 8 的字边量化成白，整页字变细变淡，收起走 GL16 才恢复。修复：灰阶页上工具栏出现只推它盖住的上、下两条（`aj_rx_toolbar_bands`），正文不动；二值页本来就是纯黑白，保持整屏。

## 12. 水波纹翻页（0.12 起默认）

用户要的是“字迹本身在变”，不是仿真卷页也不是整屏滑动：新页文字从触点向外一圈圈扩散，波前是半程灰（糊），波过后变成清晰纯黑白，把“先模糊再清晰”完整展示。

- **做法**：`continuous_du_ripple()`（components/continuous_du）。旧页帧与新页帧里“落在 8 的两侧”的差异像素，按到圆心的距离分成 `RIPPLE_STEPS`（14）个起始序号（计数排序，只存差异像素的 32 位序号，约 10~15 万个），每个像素从自己的序号开始连续驱动 `RIPPLE_PHASES`（8）个 DU 相位。每次扫描只发一个相位，所以屏上同时有三个带：没动的旧字、正在变的糊字、已清晰的新字。共 14+8=22 次扫描。每次扫描只改“正在驱动”的那几万个像素的差分字节，其余保持“不驱动”（0x88），不用逐像素扫整屏。
- **圆心**：点按/滑动用触点（`gesture_event` 记录，900 ms 内的翻页有效）；按键、电源键翻页用屏幕中心。
- **收尾**：波纹结束 back_fb 记成屏上实际的二值新页，front 放真页；连续 DU 欠驱动，所以记欠驱动账（`follow_mark`），之后任何整屏完整推先反推。“先快后精”下不再落定，停手 0.9 s 后细化（GL16 带反推）；其他刷新方式波纹后按原样落定。
- **不跟手**：水波纹是松手后触发，拖动不再有跟手卷页（`drag_arm` 对波纹返回 false，滑动手势走普通翻页）。
- **回退**：连续 DU 不可用、差异像素超过 48 万（整页大图）、旋转阅读等，退回无动画直接落定。
- **设置**：阅读设置“翻页动画”六档：关 / 水波纹（默认）/ 滑动·快 / 滑动·标准 / 仿真·快 / 仿真·标准；NVS 键 `an6`。
- **可调**：`app_book.c` 的 `RIPPLE_STEPS`（越大波越慢越宽）、`RIPPLE_PHASES`（越大越黑，扫描越多）。

## 13. 社区去残影方案调研与“墨迹附近反推”（2026-11-29）

用户要的是“清晰 + 无残影 + 无黑刷”。先说结论：**三者同时满足没有现成的“一键方案”，社区的做法都是在其中两项之间选，再加主机侧算法凑**。下面是调研到的东西，以及我们在不改波形表（保修限制）前提下落地了什么。

### 13.1 调研结论（逐条，含来源）

| 方案 | 原理 | 对 E0470 单温度波形、不改表是否可用 |
|---|---|---|
| **定期整屏 GC16（“每 N 页闪一次”）** | 整屏先反色再推，所有像素重新推一遍，清得最干净，代价是黑刷。Inkplate 文档建议每 5–10 次局部刷新做一次完整刷新；一位 7.5 寸板用户测试“每 10 次完整刷新能去残影但太慢”。[Inkplate Partial Updates](https://docs.soldered.com/inkplate/6/basics/partial-update/)、[Core Electronics 论坛](https://forum.core-electronics.com.au/t/e-ink-display-integration-ghosting-and-refresh-challenges/23151) | 可用（已有，`display_cleanup_due`），但用户不接受黑刷，只能当兜底 |
| **“旧帧基准要对”：局部刷新对着当前屏状态而不是初始基准差分** | PlanktoScope 的 SSD1680 修复：局部刷新曾对着最初基准差分，残影累积；把上一帧写进“旧”缓冲再刷即可。[PlanktoScope PR #876](https://gh.r-mj.com/fairscope/PlanktoScope/pull/876) | epdiy 的 `back_fb` 本来就是屏上实际状态，已满足；我们自己的“欠驱动账”（rd4）就是在维护这一条 |
| **用 DU 的“局部刷新 + 周期性升级为整屏刷新”** | 一个固件把局部模式定期提升为整屏，另有从不提升的“轻量局部”模式，并明说轻量模式会累积残影。[CDC badge ADR-0009](https://krim404.github.io/cdc-badge-os/dev/adr/0009-epaper-refresh-modes/) | 已有（`display.c` 的残影预算、连续 DU 上限） |
| **换波形 / 调 VCOM** | LilyGo T5‑4.7 Plus 上有人换成 ED047TC2 波形后局部刷新明显好；epdiy 维护者对 M5PaperS3 的残影怀疑是 VCOM 略偏，建议上下微调。[LilyGo EPD47 issue #93](https://github.com/Xinyuan-LilyGO/LilyGo-EPD47/issues/93)、[epdiy PR #392](https://github.com/vroland/epdiy/pull/392) | 波形表按保修条款不能动；VCOM 我们开机已从 PMU 读校准值（`panel VCOM loaded from PMU`，实测 −1580 mV），不是瓶颈 |
| **E Ink 的 REGAL（GLR16）= GL16 波形 + 主机侧图像处理** | Modos Glider/Caster 作者在 README 里明说：GL16、GLR16、GLD16 的**波形完全相同**，REGAL 需要主机端额外算法，不是靠改波形。同一段还写明：**没有不闪的 16 级灰阶模式，只有 DU4 是不闪的灰阶**。[Glider README](https://github.com/Modos-Labs/Glider) | 关键启发：“无黑刷去残影”必须靠**主机侧算法**，而波形表里已有的 GL16 本身就是 REGAL 的底座 |
| **Boox 的做法** | Boox 文档把 GC（~700 ms）写成“整屏黑闪清，消除全部残影，翻页用”，DU ~120 ms、REGAL ~300 ms 是不闪的，A2 累积残影需要 GC 清。REGAL 官方称“减少残影”，细节 E Ink 不公开。[Onyx 非官方文档](https://progressive-kiwi.github.io/onyx-inking-unofficial-docs/epd-rendering.html)、[Boox 刷新模式](https://help.boox.com/hc/en-us/articles/8569262708372-Refresh-Modes) | 没有可抄的公开算法，但它也是“日常 REGAL（不闪），清理靠 GC” |
| **Modos Caster：逐像素更新模式 + 连续 DU** | 控制器按像素记剩余相位，局部强制更新或清除可以逐像素做。[Glider/Caster](https://github.com/Modos-Labs/Glider) | 我们的 `continuous_du` 组件走同一思路，但只限 1 bit 内容，不能当全局去残影 |
| **epdiy 社区** | 公开的 issue/讨论里没有找到“零黑刷去残影”的成熟方案；常见回答是“做一次 `epd_fullclear`”或“先清屏再画”。[M5PaperS3 PR #392](https://github.com/vroland/epdiy/pull/392)、[atomic14 LilyGo EPD47](https://github.com/atomic14/diy-esp32-epub-reader/wiki/Epaper-Lilygo-EPD47) | 所以“社区里没人解决”基本属实：解决办法就是“每 N 页闪一次”。我们的目标比社区更高，需要自己做主机侧算法 |

### 13.2 为什么能做到“无黑刷去残影”（原理）

DU/GL16 差分刷只驱动“变了”的像素。旧字消失处，粒子没推到位的那一点点残余（浅灰）若目标仍是“白→白”就不会被再驱动，于是留下影子，字出现处同理。GC16 的黑刷，本质是**先整屏反色再回来，把所有像素重新满程推一遍**。

不闪的等价做法：把 back_fb 里**目标是纯白的像素记成黑、目标是纯黑的记成白**，再推 DU/GL16。这些像素就被“满程驱动一遍”：
- 本来就是目标色的像素（绝大多数）：从目标色推向目标色，**肉眼没有任何变化**，所以没有黑闪；
- 残影里的浅灰像素：被推回纯白/纯黑，**残影消失**；
- 推屏时长与面积无关，所以耗时不变（DU 约 0.27 s，GL16 约 0.47 s）。

我们的阅读器 rd4 已经在“推过跟随 DU 之后”这样做（`back_force_far`）；这次把它**提升成 `display.c` 的全局机制**，每次整屏 DU/GL16 都做，而不是仅在欠驱动账脏的时候。

### 13.3 落地（`main/display.c` 的 `deghost_far_start`）

- 只在**整屏 DU 或 GL16**推屏时生效（局部刷新、跟随 DU、GC16 不动）。
- 默认级别 1：只处理“旧页或新页有墨迹的 32 位字及其左右相邻字”，大片空白不动。理由：空白区本来没有残影，少一次“白→白”的单向过驱动，直流更平衡；这是社区“重推邻近像素”思路的最简版。
- 级别 2：整屏所有纯黑白像素都反推（最强，直流单向过驱动最多）。
- 级别 0：关。
- 设置：“电源”组里“去残影（不闪）”开关（0/1），NVS 键 `deghost`，默认开。级别 2 目前没放进设置，需要时改 `ajie_prefs_set_deghost(2)`。
- 已知局限：①“直流平衡”略差，长期高频翻页可能让白底有极轻的拖尾，真机需观察；②灰阶（1–14）像素不处理，抗锯齿字边的残影仍要靠 GL16 自身；③局部刷新（工具栏、页脚时钟）不做，以免与 epdiy 的区域裁剪冲突；④需要真机对比残影，我没法在主机上量。

### 13.4 需要真机验证

1. 阅读器“清晰文字”（DU）连翻 20 页后停手，看旧字影子是否比之前少；
2. “灰阶平滑”（GL16）同样连翻；
3. 开关“去残影”做 A/B；
4. 白底区域是否出现偏灰的拖尾（直流单向过驱动的副作用）。

## 14. 按字号分档的出字参数、黑色分隔线、触控命中区、夜间整屏间隔（2026-11）

来源：docs/EINK-EXPERIENCE.md 的 P1 文字/界面部分。

**按字号分档（`main/font/ttf_font.c`）**：只对预设模式（柔和/标准/锐利/纯黑白）生效，用户自定义色调（`ttf_set_render_tone`）不动；“文字清晰度”的语义不变，只是每一档内部随字号微调。

| 字号 | 加粗增量 | 曲线 lo/hi 平移 | 伽马倍率 | 二值阈值平移 |
|---|---|---|---|---|
| ≤20 px | +0.08 px | −6 | ×0.88 | −6 |
| 21~26 px | +0.05 px | −6 | ×0.88 | −6 |
| 27~34 px | 0 | 0 | ×1.00 | 0 |
| 35~48 px | −0.04 px | +6 | ×1.08 | +8 |
| >48 px | −0.08 px | +6 | ×1.08 | +8 |

- 预设加粗总量封顶 0.34 px（预设本身更大则保持预设值），小字不会糊成团。
- 缓存键里的 `bold` 现在随字号变（`slot_bold(size)`），不同字号的字形各自缓存。
- 色调曲线每槽预算 3 张（小/中/大字档），`shade_build` 按绘制字号取表，没有逐像素额外开销。
- 主机预览（`tools/ttf_tone_preview/run.sh`，24 px 放大图 `tone_zoom24.png` 对比前后）：24 px 锐利/纯黑白墨量 1.11→1.21 / 1.15→1.21，笔画未断，“更美好”这类多笔画字没有比之前更糊；28 px 以上与之前相同。28~40 px 指标不变，40 px 起略轻（0.92~1.05）。
- 没做的：hinting（stb_truetype 不支持）；上机实看小字观感还需要你确认，不合适就改 `k_tier_*` 与 `size_bold_delta`。

**分隔线**：`aj_hline`、`ui_hairline`、卡片内行分隔线、进度条最小态统一成黑色实线 2 px（`AJ_INK`），不再用中灰 `AJ_LINE`（灰细线在墨水屏上发脏）。`AJ_LINE` 仍用于投影和游戏棋盘细格，没动。

**触控命中区**：新增 `ui_rect_hit_pad()`（`UI_HIT_MIN` = 88 px，小于它的一边按中心外扩，只放大命中、不改视觉）。已用于书架胶囊/排序/视图键/页签、手帐页签/月历箭头/上下本书、首页卡片组的小点和按钮。相邻小目标不要用，会重叠。返回键（120×110）、设置行（96）、四入口大格本来就够大。

**夜间模式整屏清洁间隔**：反色时黑底残影更显眼，`app_present` 里把清洁预算减半。

## 15. 智能刷新、区域推屏、静置整理、灰阶条校准、温度核对（0.12.x 之后）

### 15.1 先核对：推屏时长到底和面积有没有关系

- epdiy 的 `hl_update_area` 最后都是 `epd_draw_base(整屏, …)`，用 `dirty_lines` / `dirty_columns` 只驱动变化的行段；帧周期锁在波形标定的 11.09 ms（本文 §4）。
- 日志对账（本机，2026-11-29）：`GL16/area` 平均 455 ms（最大 524），整屏 `GL16` 465 ms；`DU/area` 232 ms，整屏 DU 约 265 ms；`FOLLOW/area` 113 ms。**区域缩小到一半，GL16 几乎不变，DU 只快约 10%。**
- 结论：区域推屏**省不了时间**。它的价值是：①GL16 是“全像素”推（15→15 补白、0→0 整套抖动），只在变化的外接矩形里发生，矩形外没变的黑块/大图不再被抖；②残影账按面积记，小块推屏记得少，不会过早触发 GC16；③DU 比 GL16 快是因为相位少（20 对 37），和面积无关。

### 15.2 智能刷新（`update_display_page_smart`，设置“电源 → 智能刷新”，默认开）

页面级重画（切页、整页重画；阅读器有自己的策略，不走这里）以前一律整屏 GL16（柔和）或自动波形（流畅）。现在先扫 front/back（整屏 2×406 KB 的 PSRAM 读，估 5–10 ms）：

| 量 | 怎么得到 |
| --- | --- |
| 变化千分比 | 变化的 32 位字（8 个像素）占整屏字数的比例 |
| 有没有中间灰 | 变化的像素里有目标为 1..14 的（沿用 `gray_change_scan` 的位运算） |
| 外接矩形 | 变化字的最小/最大行与字列，按每字 8 像素换成物理像素矩形；字不跨行时才算（物理行 608 字节，4 的倍数，成立） |

决策：

1. 一点没变：残影账 < 300 → 不推屏（日志 `skip, no change`）；否则借这次整屏 GL16 整理一次。
2. 变化里没有灰 → DU（约 0.22 s，不闪）；有灰 → GL16。
3. 外接矩形外扩 24 px 后占屏 < 65% **且** 变化 < 45%：只推这块（逻辑坐标，由 `phys_to_logical_rect` 从物理矩形换算，与 epdiy 的 `_inverse_rotated_area` 互逆——我用 Python 对四种旋转各随机 2000 个矩形验证过往返一致）；否则整屏。
4. 整屏 GC16 仍由调用方的 `display_cleanup_due()`（残影预算/连续 DU 上限/强制清洁）决定，智能刷新不替它决定，只在它不触发时接手。
5. 日志：`smart present: DU|GL16 region|whole changed=.. permille rect=.. permille gray=.. ghost=.. NNC reason=..`，感知值进 `perf` 行的模式标签（`SMART/DU`、`SMART/GL16-area` 等）。

关掉它：设置里“智能刷新”关，回到旧路径（柔和＝整屏 GL16，流畅＝自动波形）。

**风险/未在真机验证**：本节代码编译通过、旋转换算和日志脚本做了主机验证，但**没有在板子上跑**（写的时候板子在深睡）。验证办法：①设置里进出几页，日志里应出现 `smart present:` 行，`perf` 里出现 `SMART/…`；②看屏上有没有“只刷了一块、别处应该变却没变”（那就是外接矩形算错了，立刻关开关并报告）；③连切 20 页后停手，旧页影子比之前少不少。

### 15.3 静置整理（`display_settle`，设置“电源 → 静置整理（不闪）”，默认关）

对应用户的“放一会就特别灰”。页面静止 45 s、没人碰、不在阅读器、不在夜间模式、残影账 ≥ 600 时，做一次整屏 GL16，并临时把去残影设为“整屏”（`s_deghost=2`：整屏每个纯黑白像素都按满程重推）。比 GC16 少一轮黑白闪。每个静止期只做一次（`s_settle_armed`，下一次推屏才重新武装）。做完残影账减半。

证据边界：E Ink 专利写到深色漂移多发生在 10–60 s（EINK-EXPERIENCE §3.1-4），但那是通电期间；我们没有断电后松弛的资料，所以这是**默认关的实验项**。日志 `settle: GL16 whole screen, ghost A -> B`。

### 15.4 灰阶条校准页（设置 → 图片 → 灰阶条校准）

`app_ajie_graycal.c`：每行左边是纯灰块（第 5..11 级），右边是 1 像素黑白棋盘（平均亮度 = 黑白中点），点和棋盘看起来最接近的一行。纯灰块**越暗**才接近棋盘 → 这块屏的灰整体偏亮 → 图片要加深；**越亮**才接近 → 偏暗 → 提亮。映射到“灰阶曲线”五档：

| 选的级别 | 曲线 |
| --- | --- |
| ≥ 10 | 提亮 |
| 8–9 | 不调整 |
| 7 | 轻微加深（默认） |
| 6 | 加深 |
| ≤ 5 | 强加深 |

这是肉眼校准的近似，不是仪器测量；想要更准仍按 EINK-EXPERIENCE 末尾的“拍灰阶条”方法。页内还有“恢复默认”。

### 15.5 温度核对

- `power_up()` 每次推屏前调 `epd_poweron()` 并 `temp_refresh()`；温度来自 SY7636A 上电时读的状态寄存器（`sy7636a_last`），HV 轨空闲 8 s 后断电，所以**每一次操作爆发的第一次推屏前温度是新读的**，连续操作期间沿用爆发开头的值（几秒到几十秒，温度变化可忽略）。
- 本机实测 24–28 °C，E0470 波形只有一个 0–50 °C 档，所以温度目前**只影响残影预算权重**（< 15 °C ×1.5，< 8 °C ×2）。
- 低温（< 15 °C）更保守的做法：已有的权重加倍意味着整屏清洁更勤；若要进一步，可把 `DISPLAY_COLD_FULL_GC16` 打开（低于 10 °C 整屏 GC16 用未裁剪的 48 相厂商表，多约 130 ms）。该宏默认关，需要冷环境实测后再开；**没有冷箱数据，不建议盲开**。
- 日志里智能刷新和静置整理的行末带 `NNC`，`tools/display_log_report.py` 会汇总最低/最高温度，低于 15 °C 时提示。

### 15.6 日志检查脚本

`tools/display_log_report.py LOG [LOG…]`（或 `--json`、`-` 读标准输入）：统计每种刷新方式（`perf` 行的 `mode=`）的次数/平均/最大耗时，GC16 次数、占比、相邻两次的间隔（推屏次数与秒数，换日志或重启自动断开），`promote to GC16` / `promote DU to GL16` 次数，智能刷新的区域/整屏与原因分布，静置整理次数，阅读器落定方式，面板温度范围。已用本机 turn2/turn6 日志试跑通过。

## 16. 联网下载时的行缓冲欠载 / Line-buffer underrun while downloading

**现象 / Symptom**：在“下载字体”页，每次推屏后日志里偶尔出现 `W read_pico: line queue underrun, pclk back to 12 MHz`（来自 `guard_draw_result`，底下是 epdiy 的 `EPD_DRAW_EMPTY_LINE_QUEUE`）。一旦触发，像素时钟会退回 12 MHz 并整屏重刷，之后一直用 12 MHz。

**读码结论 / From the code**：epdiy 的两个喂线任务 `epd_prep`（每核一个）优先级是 `configMAX_PRIORITIES - 1`，下载任务 `fontdl`（优先级 4）抢不过它们，所以不是 CPU 调度。FULL 档一行 16 µs、预填 32 行，只有约 0.5 ms 的余量；能把喂线拖过 0.5 ms 的是内存带宽和中断：TLS 解密、SD 写入（DMA 读 PSRAM）和 Wi-Fi 接收中断同时在跑，而推屏期间喂线任务读的帧缓冲也在 PSRAM。字体商店页又每 1.5 s、每 2% 就重画一次，约 0.4 s 的推屏占了近一半时间，所以撞上的概率很高。冒烟测试里查到的另一类来源（堆诊断遍历任务表、调试控制台往 USB 串口写长行）已在 0.13.1 修掉。
The two epdiy feed tasks run at the maximum priority on both cores, so the download task cannot preempt them: this is memory bandwidth and interrupt latency, not scheduling. The FULL profile has about 0.5 ms of slack (32 prefilled lines at 16 us); TLS decryption, SD writes (DMA from PSRAM) and the Wi-Fi receive interrupts running at the same time can eat it, and the frame buffer the feed reads is in PSRAM too. The font store also redrew every 1.5 s / 2 %, so pushes (about 0.4 s each) covered nearly half the time.

**缓解 / Mitigation**（代码已改，**还没在真机上验证**）：
1. `main/ajie_net.c` 的 `ajie_https_download`：每次读之前，如果屏幕正在推送（`display_push_busy()`）就等，最多 1.5 s；TCP 窗口会挡住发送方，不丢数据。所有联网下载（字体商店、固件更新、词书）都受益。
2. 字体商店页进度重画从“每 2% 且 1.5 s”改成“每 5% 且 4 s”，推屏次数大约少到四分之一。
3. 备选（没做，需要真机试）：把 FULL 档预填行数从 32 提到 40~48，余量从 0.5 ms 提到 0.64~0.77 ms；`read_pico_epd_timing.c` 的 `epd_lcd_set_prefill_lines`。
Fixes: the download loop waits (at most 1.5 s) while a panel push is running, and the font store redraws on 5 % steps at most every 4 s. Not verified on the device yet. A fallback to try on hardware: raise the FULL-profile prefill from 32 to 40-48 lines.

**验证方法 / How to verify**：板子连 USB、连 Wi-Fi，应用 → 字体商店下载一个大字体，同时录日志：`python3 tools/display_log_report.py` 或直接 grep `underrun`，应该不再出现 `line queue underrun`，下载耗时变化不大。

## 17. 开书瞬间的行缓冲欠载：根因是调试控制台 `state` 在刷屏时遍历堆 / Underrun at book open: the console `state` walked the heap during a push

**现象 / Symptom**：冒烟里约一半的运行在“打开书”那一刻出现 `E epdiy: line buffer underrun occurred!`，随后 `read_pico_epd_timing.c` 的自适应把像素时钟永久降到 12 MHz（本次开机内）。

**复现 / Repro**：`tools/repro_open_underrun.py`（复位 → 握手 → 循环 N 次“进书架 → 开书 → 回书架”）。关键是 `--poll`：开书后立刻每 0.5 s 发一次 `!aj state`，和冒烟脚本一样。不加 `--poll`（只发 `goto`，不查状态）40 个循环 0 次欠载；加了 `--poll --tour --scale 0.3 --shelf-wait 1.0` 10 个循环 4 次欠载（发生在“正在解析图书…”之后第一次整书推屏前后，日志里欠载总是紧跟一条 `AJ STATE`）。

**根因 / Root cause**：串口任务 `ajie_dbg` 处理 `!aj state` 时调用 `heap_caps_get_largest_free_block()` / `heap_caps_get_free_size()`。这类调用遍历空闲块链表，持堆锁并关中断（临界区）。主任务正在推屏时，epdiy 的 `retrieve_line_isr` 被推迟几十微秒以上，行队列被抽空，就是欠载。和 §16 里 heapdiag 的 30 s 欠载是同一个机制。冒烟开书后立刻轮询 `state`，所以几乎每次都会撞上开书的第一次推屏。设备正常使用中不会有人发 `!aj state`，用户路径不受影响。

**修复 / Fix**（`main/ajie_debug_console.c`，不动 epdiy 与时序参数）：
1. 串口任务不再自己遍历堆，改为置位 `s_heap_want`，由主循环在 `ajie_debug_loop_tick()`（两次推屏之间）取一次样，串口任务最多等 3 s。
2. 主循环 1 s 内没取（长操作但没在推屏）且 `display_push_busy()` 为假时，串口任务自己取，保证 `state` 不会因主循环忙而超时；推屏中则继续等主循环。
3. `tools/smoke/smoke.py`：`state()` 超时 4 s → 5 s，夜间开/关和收尾断言的等待放宽到 25 s。原因：另有一个与欠载无关的现象，安静空闲时板子偶尔隔 4~9 s 才处理一条串口命令（修复前的冒烟日志里就有 4.5 s 的 `state` 间隔；加一点串口日志后就不再出现，疑似 USB-Serial-JTAG 空闲时的响应延迟，未查清）。它只影响调试口回复速度，不影响阅读与翻页，留作后续。

**验证 / Verification**（板子 ESP32-S3，同一本 5 MB EPUB）：
- 复现脚本 `-n 20 --tour --scale 0.3 --shelf-wait 1.0 --poll --settle 3`：修复前 10 个循环 4 次欠载，修复后 20 个循环 0 次欠载，也没有“pclk back to 12 MHz”。
- 冒烟脚本连续 5 次：E 级欠载日志 0 次、无 panic、无看门狗；翻页准备耗时 P95 与修复前一致（36 ms 量级，上限 120）。
- 翻页可见耗时不变（中位约 495 ms）。

**注意 / Notes**：别的地方如果也在推屏期间遍历堆（`ajie_reliability.c`、`ajie_kosync.c`、`weread.c`），同样会欠载；它们目前在主任务或推屏之外跑，没观察到问题，但新增遍历堆的调试代码要遵守“只在 `display_push_busy()` 为假时做”。
