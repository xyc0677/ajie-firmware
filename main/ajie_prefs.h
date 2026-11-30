/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 自己的偏好设置，存在 NVS 命名空间 "ajie"，和官方 settings 分开。
 * AJie's own preferences in NVS namespace "ajie", separate from the official settings.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    AJ_SAVER_COVER = 0,   ///< 当前书封面 / Current book cover
    AJ_SAVER_POEM,        ///< 日期与诗文 / Date and poem
    AJ_SAVER_PHOTO,       ///< TF 卡 screensaver 文件夹图片 / Pictures from the TF screensaver folder
    AJ_SAVER_CLASSIC,     ///< 官方锁屏图 / Official lock image
    AJ_SAVER_STATS,       ///< 阅读足迹：统计与热力图 / Reading footprint: stats and heatmap
    AJ_SAVER_RESUME,      ///< 保留当前页，角上画月亮 / Keep the current page with a moon badge
    AJ_SAVER_ALMANAC,     ///< 老黄历 / Almanac
    AJ_SAVER_CALENDAR,    ///< 日历页：撕页日历 + 月历 / Calendar page: tear-off day and month grid
    AJ_SAVER_MOSAIC,      ///< 方块拼贴：几何方块 + 日期卡 / Block mosaic: geometric tiles and a date card
    AJ_SAVER_FRAME,       ///< 图片锁屏：相框文件夹，固定/顺序/随机 / Picture lock: the frame folder, fixed / in order / random
    AJ_SAVER_TICKET,      ///< 阅读小票：封面、进度、剩余时间、累计时长 / Reading ticket: cover, progress, time left, total time
    AJ_SAVER_OVERLAY,     ///< 透明图片：TF 卡 .ajie/overlay 的透明 PNG 叠在休眠前那一页（或纯白底）上 / Transparent PNG from .ajie/overlay over the page before sleep (or plain white)
    AJ_SAVER_COUNT,
} aj_saver_t;

typedef enum { AJ_SORT_RECENT = 0, AJ_SORT_TITLE, AJ_SORT_ADDED, AJ_SORT_COUNT } aj_sort_t;  // 只能往后加 / append only

typedef enum {
    AJ_HOME_STATS = 0,  ///< 阅读概览（统计 + 热力图）/ Reading overview (stats + heatmap)
    AJ_HOME_CALENDAR,   ///< 月历 / Month calendar
    AJ_HOME_POEM,       ///< 今日诗词 / Today's poem
    AJ_HOME_RECENT,     ///< 最近阅读 / Recent books
    AJ_HOME_WEATHER,    ///< 天气 / Weather
    AJ_HOME_COUNTDOWN,  ///< 倒数日 / Countdowns
    // 第三批（只能往后加，NVS 存的是下标）/ Third batch (append only; NVS stores the index)
    AJ_HOME_WORLD,      ///< 世界时钟 / World clock
    AJ_HOME_PROGRESS,   ///< 时间进度 / Time progress
    AJ_HOME_MOON,       ///< 月相 / Moon phase
    AJ_HOME_SUN,        ///< 日出日落 / Sunrise and sunset
    AJ_HOME_TERMS,      ///< 节气节日 / Solar terms and festivals
    AJ_HOME_DEVICE,     ///< 电量与存储 / Battery and storage
    AJ_HOME_ACHIEVE,    ///< 下一个成就 / Next achievement
    AJ_HOME_TODO,       ///< 待办 / To-dos
    AJ_HOME_MEMO,       ///< 便签 / Sticky note
    AJ_HOME_HA,         ///< 家居（Home Assistant）/ Home Assistant
    AJ_HOME_DAILY,      ///< 每日一篇 / Daily article
    AJ_HOME_HABITS,     ///< 习惯打卡 / Habits
    AJ_HOME_AGENDA,     ///< 日程（ICS 订阅）/ Agenda (ICS subscriptions)
    AJ_HOME_COUNT,
} aj_home_widget_t;

/// 开机读一次。/ Load once at boot.
void ajie_prefs_init(void);

aj_saver_t ajie_prefs_saver(void);
void ajie_prefs_set_saver(aj_saver_t v);
const char* ajie_saver_name(aj_saver_t v);

/// 自动休眠分钟数，0 表示不自动休眠。/ Auto-sleep minutes; 0 disables it.
int ajie_prefs_auto_sleep_min(void);
/// 在 2/5/10/30/不休眠 之间轮换。/ Cycle through 2/5/10/30/never.
void ajie_prefs_cycle_auto_sleep(void);
/// 直接设分钟数（只接受 0/2/5/10/30）。/ Set minutes directly (0/2/5/10/30 only).
bool ajie_prefs_set_auto_sleep(int minutes);
void ajie_prefs_set_style(int v);
void ajie_prefs_set_clock_style(int v);
void ajie_prefs_set_home_widget(int v);

/// 是否已同意微信读书的风险说明。/ Whether the WeRead risk notice was accepted.
bool ajie_prefs_weread_ok(void);
void ajie_prefs_set_weread_ok(void);

/// 界面风格：0 方块（黑框投影，默认）/ 1 简约（黑色圆角细框）。/ UI style: 0 Blocks (default) / 1 Simple.
int ajie_prefs_style(void);
void ajie_prefs_cycle_style(void);
const char* ajie_style_name(int v);
/// 时钟样式（aj_clock_style_t）。/ Clock style (aj_clock_style_t).
int ajie_prefs_clock_style(void);
void ajie_prefs_cycle_clock_style(void);
const char* ajie_clock_style_name(int v);
/// 首页卡片组：出现在首页卡片组里的小组件位掩码（位 = aj_home_widget_t），首页组件本身总是排在书卡后第一张。
/// / Home card deck: bit mask of widgets in the deck (bit = aj_home_widget_t); the chosen home widget is always the first after the book card.
/// 精简模式：应用页只留阅读相关的应用（整机设置，默认关）。/ Lean mode: the apps page keeps reading-related apps only (device-wide, default off).
bool ajie_prefs_lean(void);
void ajie_prefs_set_lean(bool on);
uint32_t ajie_prefs_home_cards(void);
void ajie_prefs_toggle_home_card(int w);
aj_home_widget_t ajie_prefs_home_widget(void);
void ajie_prefs_cycle_home_widget(void);
const char* ajie_home_widget_name(aj_home_widget_t v);
/// 联网时自动对时（默认开）。/ Sync the clock when online (default on).
bool ajie_prefs_auto_time(void);
void ajie_prefs_set_auto_time(bool on);
/// 刷新方式：0 清晰（切页整屏 GC16，会闪一下）/ 1 柔和（切页 GL16 不闪，按累计残影清屏）/
/// 2 流畅（界面字纯黑白 + 自动波形：只有黑白变化 DU，有灰 GL16）。详见 app_loop.c 与 docs/DISPLAY-NOTES.md §7。
/// Refresh: 0 Crisp (GC16 on page change, flashes) / 1 Soft (GL16, no flash, cleanup by accumulated ghost) /
/// 2 Smooth (binary UI text + auto waveform: DU for black/white changes, GL16 with grays).
int ajie_prefs_refresh(void);
void ajie_prefs_set_refresh(int v);
/// 文字清晰度（界面字体）：0 柔和 / 1 标准 / 2 锐利（默认）/ 3 纯黑白；与 ttf_render_mode_t 同序。
/// Text clarity (UI font): 0 soft / 1 standard / 2 sharp (default) / 3 binary; same order as ttf_render_mode_t.
int ajie_prefs_text_clarity(void);
void ajie_prefs_set_text_clarity(int v);
/// 开书动画（只在打开书时）。/ Book-opening animation (only when opening a book).
bool ajie_prefs_open_anim(void);
void ajie_prefs_set_open_anim(bool on);
/// 阅读时三个键用来翻页（关掉则阅读时也是返回 / 首页 / 面板）。/ Keys turn pages while reading.
/// 阅读时电源键翻页：单击下一页、双击上一页、长按电源菜单。/ Power key turns pages while reading: 1 click next, 2 clicks previous, hold = power menu.
/// 图片锁屏：换图方式 0 随机 1 顺序 2 固定；样式 0 铺满 1 叠加日期和时间 2 叠加仅日期；顺序/固定用的下标。
/// Picture lock: pick mode 0 random 1 in order 2 fixed; style 0 full 1 clock overlay; the index for order/fixed.
int ajie_prefs_frame_mode(void);
void ajie_prefs_set_frame_mode(int v);
int ajie_prefs_frame_style(void);
void ajie_prefs_set_frame_style(int v);
int ajie_prefs_frame_index(void);
void ajie_prefs_set_frame_index(int v);
/// 透明图片屏保：背景 0 休眠前那一页 1 纯白底；位置 0 居中 1 右下角 2 铺满；换图 0 随机 1 顺序；顺序用的下标。
/// Transparent-picture saver: background 0 the page before sleep 1 plain white; position 0 centre 1 bottom-right 2 fill; pick 0 random 1 in order; the order index.
int ajie_prefs_overlay_bg(void);
void ajie_prefs_set_overlay_bg(int v);
int ajie_prefs_overlay_pos(void);
void ajie_prefs_set_overlay_pos(int v);
int ajie_prefs_overlay_pick(void);
void ajie_prefs_set_overlay_pick(int v);
int ajie_prefs_overlay_index(void);
void ajie_prefs_set_overlay_index(int v);
/// 夜间模式（全局反色）：只存设置；生效用 display_set_invert。/ Night mode (global invert): stores the setting only; apply with display_set_invert.
/// 去残影级别（display.c 墨迹附近反推）。/ Deghost level (near-ink far start in display.c).
int ajie_prefs_deghost(void);
void ajie_prefs_set_deghost(int v);
bool ajie_prefs_night(void);
void ajie_prefs_set_night(bool on);
/// 图片显示：抖动矩阵 0 Bayer4（默认）1 Bayer8 2 蓝噪声；灰阶曲线档 0..4（默认 1）；自动色阶（默认开）。
/// Image display: dither matrix 0 Bayer4 (default) 1 Bayer8 2 blue noise; gray curve step 0..4 (default 1); auto levels (default on).
int ajie_prefs_img_dither(void);
void ajie_prefs_set_img_dither(int v);
int ajie_prefs_img_gamma(void);
void ajie_prefs_set_img_gamma(int v);
bool ajie_prefs_img_levels(void);
void ajie_prefs_set_img_levels(bool on);
void ajie_prefs_apply_image(void);
/// 智能刷新：页面级重画按变化量选 DU/GL16、变化小只推外接矩形（默认开）。/ Smart present: page-level repaints pick DU/GL16 by what changed and push only the bounding box when small (default on).
bool ajie_prefs_smart_refresh(void);
void ajie_prefs_set_smart_refresh(bool on);
/// 静置整理：页面静止约 45 s 后做一次不闪的整屏 GL16，收回灰度漂移（默认关；阅读中、夜间不做）。/ Idle settle: after ~45 s of stillness one flash-free whole-screen GL16 pulls back drift (default off; not while reading or in night mode).
/// 无封面的书按书名生成封面（默认开）。 / Generate a cover for books without one (default on).
bool ajie_prefs_gen_cover(void);
void ajie_prefs_set_gen_cover(bool on);
/// 阅读笔记导出后推送到 WebDAV / Webhook（默认全关）。 / Push exported notes to WebDAV / a webhook (all off by default).
bool ajie_prefs_notes_dav(void);
void ajie_prefs_set_notes_dav(bool on);
const char* ajie_prefs_notes_hook(void);
void ajie_prefs_set_notes_hook(const char* url);
bool ajie_prefs_idle_settle(void);
void ajie_prefs_set_idle_settle(bool on);
/// 刷屏期间的点按补发（实验项，默认关）。/ Replay taps made during a push (experiment, off by default).
bool ajie_prefs_touch_catch(void);
void ajie_prefs_set_touch_catch(bool on);
/// 屏幕键盘的中/英模式（拼音输入），记住上次用的。/ The on-screen keyboard's Chinese (pinyin) / English mode, remembered.
bool ajie_prefs_ime_zh(void);
void ajie_prefs_set_ime_zh(bool on);
bool ajie_prefs_pwr_turn(void);
void ajie_prefs_set_pwr_turn(bool on);
/// 电源键双击 = 上一页（关掉后双击只算两次下一页，不会误回上一页）。/ Power-key double click = previous page (off: two quick presses are just two next-page turns).
bool ajie_prefs_pwr_dbl(void);
void ajie_prefs_set_pwr_dbl(bool on);
/// 传书后按书里的书名和作者给文件改名（默认关）。/ Rename uploaded books from their title and author (off by default).
bool ajie_prefs_rename_by_title(void);
void ajie_prefs_set_rename_by_title(bool on);
/// 指定的书架目录（绝对路径，空 = 未指定）；书库会把它当作额外的书目录扫描。
/// / Custom shelf folder (absolute path, empty = none); the library scans it as an extra book root.
/// 设备名称：显示在设置名字卡、开机画面、关于页、屏保署名等品牌位置，默认 "AJie"，最多 16 个字符（UTF-8 按字符计）；
/// 空串回到默认。技术标识（热点名、日志、命名空间）不变。
/// Device name shown in the brand spots (settings card, splash, About, screensaver captions): default "AJie", at most 16
/// characters (UTF-8 counted by character); an empty string restores the default. Technical identifiers do not change.
#define AJ_DEVICE_NAME_DEFAULT "AJie"
#define AJ_DEVICE_NAME_CHARS 16
#define AJ_DEVICE_NAME_BYTES 64
const char* ajie_prefs_device_name(void);
void ajie_prefs_set_device_name(const char* name);
/// 头像字母：拉丁取前两个字母大写，汉字取前两个字。/ Avatar letters: first two Latin letters upper-cased, or the first two CJK characters.
void ajie_prefs_device_initials(char* out, size_t cap);
/// 把 text 里的 "AJie" 换成设备名称（给带品牌名的整句用，如“欢迎使用 AJie”）。/ Replace "AJie" in text by the device name (for whole sentences such as "Welcome to AJie").
void ajie_prefs_brand(char* out, size_t cap, const char* text);
const char* ajie_prefs_shelf_dir(void);
void ajie_prefs_set_shelf_dir(const char* dir);
bool ajie_prefs_key_turn(void);
void ajie_prefs_set_key_turn(bool on);
/// 恢复 AJie 自己的默认设置（不动书、进度、统计和账号）。/ Restore AJie defaults (books, progress, stats and accounts untouched).
void ajie_prefs_reset(void);

/// 书架视图：0 封面（3×2）/ 1 列表 / 2 书架（4×3 紧凑）。/ Shelf view: 0 covers (3x2), 1 list, 2 shelf (compact 4x3).
int ajie_prefs_shelf_view(void);
void ajie_prefs_set_shelf_view(int v);
aj_sort_t ajie_prefs_sort(void);
void ajie_prefs_set_sort(aj_sort_t v);

/* ---- 时区 / Time zone ---- */

#define AJ_TZ_AUTO 9999  ///< 网页设置里“自动”的取值 / The "auto" value in web settings

/// 本地时区偏移（分钟，默认 +480）。/ Local UTC offset in minutes (default +480).
int ajie_prefs_tz_offset_min(void);
/// 只接受 -720..+840 且为 15 的倍数。/ Accepts -720..+840 in 15-minute steps.
void ajie_prefs_set_tz_offset_min(int minutes);
/// 自动：天气更新时按城市所在时区设置。/ Auto: set from the weather city's zone on each weather update.
bool ajie_prefs_tz_auto(void);
void ajie_prefs_set_tz_auto(bool on);
/// “UTC+8”“UTC-3:30”。/ "UTC+8", "UTC-3:30".
void ajie_tz_name(int minutes, char* out, int n);


/* ---- 主题：只在方块风格内变化，按用户存 / Theme: variations within the Blocks style, stored per user ---- */

/// 图标风格：0 线条（白底图标块）/ 1 实心（黑底白图标）。/ Icon style: 0 line (white tiles) / 1 solid (black tiles).
int ajie_prefs_icon_style(void);
void ajie_prefs_set_icon_style(int v);
/// 装饰密度：0 简洁（不画标题花饰、角标、方块尾巴）/ 1 标准 / 2 丰富（卡片加角标）。
/// Ornament density: 0 plain (no rule ornaments, corner marks or square tails) / 1 standard / 2 rich (cards get corner marks).
int ajie_prefs_deco(void);
void ajie_prefs_set_deco(int v);
/// 首页时钟：0 大 / 1 小（腾出空间给组件）。/ Home clock: 0 large / 1 small (more room for the widget).
int ajie_prefs_clock_size(void);
void ajie_prefs_set_clock_size(int v);
/// 开机诗句：0 内置 / 1 自定义（传书网页上传 TXT）。/ Boot poems: 0 built-in / 1 custom (TXT from the transfer page).
int ajie_prefs_poems(void);
void ajie_prefs_set_poems(int v);
/// 屏保图片包：screensaver 下的子文件夹名，空 = 根目录。/ Screensaver pack: a subfolder of screensaver, empty = the root.
#ifndef AJ_SAVER_ROOT
#ifdef AJ_SAVER_PHOTO_DIR  // 主机预览会把它指到测试目录 / Host previews point this at a test folder
#define AJ_SAVER_ROOT AJ_SAVER_PHOTO_DIR
#else
#define AJ_SAVER_ROOT "/sdcard/screensaver"
#endif
#endif
const char* ajie_prefs_saver_pack(void);
void ajie_prefs_set_saver_pack(const char* name);
void ajie_prefs_saver_dir(char* out, int n);

/// 自定义诗句来源（ajie_theme 注册）；选了“自定义”且有内容时返回，否则 NULL 用内置。
/// Custom poem source (registered by ajie_theme); returned when "custom" is chosen and non-empty, else NULL (built-in).
typedef struct {
    int (*count)(void);
    bool (*line)(int index, char* out, size_t n);
} aj_poem_src_t;
const aj_poem_src_t* ajie_prefs_poem_src(void);
void ajie_prefs_set_poem_src(const aj_poem_src_t* src);
