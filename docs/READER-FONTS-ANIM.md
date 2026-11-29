# 阅读器：字体适用性与翻页动画调研

> 调研用 WebSearch 做了一轮标准检索。能确认的写“已确认”，搜不到原文的写“未确认”，不凭印象补。

## 1. 字体

| 主题 | 结论 | 来源 / 状态 | 对 AJie |
|---|---|---|---|
| 缺字回退（tofu） | 通用做法：按优先级列表依次找有这个字的字体，都没有才画方框（.notdef）。MuPDF 随带 DroidSansFallback 做 CJK 兜底。 | [Unicode 字体回退词条](https://unicodefyi.com/glossary/font-fallback/)、[MuPDF 字体说明](https://ghostscript.com/~robin/mupdf_explored/mupdf_exploredse84.html)（已确认）。KOReader/crengine 自己的回退链顺序**未确认**（搜索没有给出源码级说明）。 | 已有：卡上字体缺字 → 内置 ChillDuanSans（`ttf_font.c` `fallback_glyph`）。本次补：两者都没有时计入“缺字率”并显示在字体页底部。 |
| 回退顺序的陷阱 | 回退列表里“先命中”的字体会赢，即使字形风格/语言不对。 | [Fedora CJK 字体偏好讨论](https://discussion.fedoraproject.org/t/cjk-font-preference-configuration/96397/7)（已确认） | 我们只有“卡上字体 → 内置”两层，内置是简体常用字集，日文汉字字形可能偏简体风格；不改。 |
| 竖排标点 `vert` / `vrt2` | `vert` 是 GSUB 单一替换，竖排时把标点等换成竖排字形；`vrt2` 提供预旋转字形，两者不应同用；不能对所有字形无差别启用。 | [OpenType 规范 features_uz](https://learn.microsoft.com/typography/opentype/spec/features_uz)、[Adobe CJK 博客](https://ccjktype.fonts.adobe.com/2015/09/to-v-or-not-to-v.html)（已确认） | stb_truetype **不读 GSUB**（搜索未直接确认，是依据其公开接口的推断）。`book_layout.c` 的 `vclass()` 已按码点把句读移到右上、括号/破折号/拉丁旋转 90°，等价于最常用的 vert 效果，所以不引入 GSUB 解析。 |
| 字体“适用性检测” | 没有找到阅读器里现成的做法。 | 未确认 | 自己做：直接读字体文件 cmap（格式 4 和 12），对一段样本文字（常用/次常用/生僻字、标点、假名、字母）算覆盖率，字体列表里显示 高/中/低。不占字体槽、不加载字形。 |
| 按脚本分字体（拉丁/数字单独字体） | KOReader 有“后备字体/按脚本字体”设置，细节**未确认**。 | 未确认 | **没做**：我们的排版引擎一次只用一个字体槽，逐字换槽要改测宽、缓存和锁序，风险高；现状是内置字体兜底。 |
| 可变字体字重轴 | 已有：内置字体是静态 wght600（空间限制）；卡上可变字体可用 `ttf_set_weight`。 | 项目内已有 | 不改。 |

## 2. 翻页动画

| 主题 | 结论 | 来源 / 状态 |
|---|---|---|
| Moon+ Reader | 有 5 种翻页动画（具体名字没查到完整清单），设置在 Visual Options 底部的 Page Flip Animation，另有翻页速度；有“Apple – Real Page Turning Effect”（仿真翻页）和横向翻页。 | [MobileRead wiki](https://wiki.mobileread.com/wiki/Moon+%20Reader)、[MobileRead 论坛](https://www.mobileread.com/forums/showthread.php?p=2191435)（部分确认） |
| 墨水屏上的动画评价 | 动画在墨水屏上“卡顿、留残影”，用户普遍要求能关掉。 | [Zotero 论坛](https://forums.zotero.org/discussion/comment/499240)、[Logos 论坛](https://community.logos.com/discussion/comment/1242135)（已确认） |
| Boox 自己的动画选项 | **未确认**（没搜到 Boox 官方页面）。 | 未确认 |
| 按条带/按行逐段换页 | 有专利描述：只把当前页的部分行换成下一页对应的行，避免整屏闪烁；条带式更新做成一系列步骤，看起来像动画。 | [Progressive page transition（US 9529432）](https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/9529432)、[Content presentation on display screens（US 11587532）](https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/11587532)（已确认） |
| 过渡区减少边缘残影 | 对变化区域留一圈过渡带逐步变化，减少边缘残影。 | [Low-ghosting partial updates（US 12718778）](https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/12718778)（已确认） |
| 过程帧用什么波形 | 动画/翻页用最快的 1 位模式；GC16 才用来清累积残影；每 5–10 次局部刷新做一次整屏。 | [ESPHome IT8951](https://esphome.io/components/display/it8951/)、[Waveshare E-Paper 文档](https://docs.waveshare.com/ESP32-Peripheral-Tutorials/Display/E-Paper)（已确认） |
| “百叶窗/交错行”的成品实现 | 没找到公开的成熟实现，只有原理依据，需要自己做原型。 | 未确认 |

### 适合我们 E0470 的判断

- 屏幕推屏时长与面积无关（见 `DISPLAY-NOTES.md`），所以每个动画只能**少推几帧**：本次的 5 种擦除类样式都是“1 个中间关键帧（跟随 DU，约 80 ms）+ 落定”，总时长约 0.35–0.5 s。
- 帧内容全是旧页与新页的**二值拼接**（memcpy / 位掩码），不画纸张、阴影或灰色，所以过程帧不会留灰色残影；落定仍由阅读器现有的刷新方式负责。
- 因为每帧是整屏变化，拖动跟手没有意义，擦除类样式只用于点按/按键/电源键翻页。

## 3. 本次新增

- 翻页动画新增 5 种：**百叶窗**（18 条竖条带各自从一侧换成新页）、**中心展开**、**逐行擦除**（下一页自上而下，上一页自下而上）、**淡入淡出**（4×4 有序点阵，每个点逐步由旧页换成新页）、**上下推**。默认仍是“关”。NVS 键 `an9`。
- 字体页：每个字体显示“覆盖 高/中/低”（≥97% / ≥85% / 其余，样本约 200 字）；页面底部显示最近的缺字统计。
- 没做：按脚本分字体、GSUB `vert`（理由见上表）。
