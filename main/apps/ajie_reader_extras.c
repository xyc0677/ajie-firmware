/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 阅读器增强的绘制、命中、偏好与截图。说明见 ajie_reader_extras.h。
 * Drawing, hit tests, preferences and screenshots for the AJie reader extras; see ajie_reader_extras.h.
 */
#include "ajie_i18n.h"
#include "ajie_reliability.h"
#include "ajie_reader_extras.h"
#include "ajie_prefs.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ajie_reader_more.h"
#include "book_progress.h"
#include "book_image.h"
#include "ajie_nvs_schema.h"
#include "ajie_ui.h"
#include "display.h"
#include "ajie_zhconv.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "ajie_userdata.h"
#include "nvs.h"
#include "read_pico_pmu.h"
#include "ttf_font.h"
#include "ui_kit.h"

#ifndef AJ_RX_SHOT_DIR
#define AJ_RX_SHOT_DIR "/sdcard/screenshots"
#endif

static const char* TAG = "ajread";

/* ---- 偏好 / Preferences ---- */

#define NS "ajread"
static uint8_t s_status = AJ_RX_ST_DEFAULT;
static uint8_t s_guide = AJ_RX_GUIDE_OFF;
// 排版档位：行距 0 紧凑 1 标准 2 宽松；边距 0 窄 1 中 2 宽；段距 0 无 1 小 2 大。
// Typesetting steps: pitch 0 tight 1 normal 2 loose; margin 0 narrow 1 medium 2 wide; paragraph gap 0 none 1 small 2 large.
static uint8_t s_line = 3, s_margin = 3, s_para = 2, s_indent = 2, s_anim = 0;
// AJie 排版扩展：上下边距档、字距档、字重档与五个开关。/ AJie typesetting extras: top/bottom margin step, tracking step, weight step, five switches.
// s_indent 现在是首行缩进字数 0..3（默认 2）。/ s_indent is now the first-line indent in ems, 0..3 (default 2).
static uint8_t s_mtb, s_track = 1, s_weight, s_justify, s_kinsoku = 1, s_hang, s_autospace, s_autofmt = 1;
// 阅读刷新方式与换章全刷（AJie 刷新改版）。/ Reader refresh mode and chapter flash (AJie refresh revision).
// AJie rd4：默认改为灰阶平滑——主机对比（tools/ttf_bw_preview）里二值字的感知误差是灰阶的 2–4 倍，曲笔斜笔的台阶
// 去不掉（stb 的覆盖率本来就是精确面积，超采样后再二值并不会更准）。清晰文字保留为可选。
// AJie rd4: smooth gray is the default now - in host comparisons (tools/ttf_bw_preview) binary glyphs carry 2-4x the
// perceptual error of gray ones and the steps on curves and diagonals cannot be removed (stb coverage is already the
// exact area, so supersampling before thresholding is no more accurate). Crisp text stays as an option.
static uint8_t s_refresh = AJ_RX_RF_TEXT, s_chflash = 0;
static uint8_t s_widow = 1;  // 孤行寡行控制（默认开）/ widow-orphan control (default on)
static uint8_t s_remain = 1, s_swipe;  // 页脚剩余提示档、仅滑动翻页 / footer remaining hint step, swipe-only turning
// 阅读背景：0 白底 1..3 方格 浅中深 4..6 边框 浅中深。/ Reading background: 0 plain, 1..3 grid, 4..6 border.
#define BG_STYLES 7
static uint8_t s_bg;
static volatile bool s_ring_stale;
// 翻页动画档位：0 关，1 仿真翻页·快（默认，2 个关键帧 + 落定），2 仿真翻页·标准（原 8 帧）。老键值 1 正好落在“快”。
// Animation steps: 0 off, 1 curl fast (default, 2 keyframes + landing), 2 curl standard (the old 8 frames). The old
// stored value 1 maps to fast.
#define ANIM_STEPS 11  // 0 关 1 水波纹 2 滑动·快 3 滑动·标准 4 仿真·快 5 仿真·标准 / 0 off 1 ripple 2 slide fast 3 slide std 4 curl fast 5 curl std 6 blind 7 centre 8 line wipe 9 fade 10 push
// 整屏刷新间隔档位：每页 / 3 / 6 / 10 / 从不，默认每 6 页（同 Kindle）。
// Full-refresh interval steps: every page / 3 / 6 / 10 / never; every 6 pages by default (as on Kindle).
#define FLASH_STEPS 5
static uint8_t s_flash = 2;
static const uint8_t k_flash_pages[FLASH_STEPS] = { 1, 4, 8, 12, 0 };
#define N_LINE 7
#define N_PARA 5
#define N_MARGIN 7
#define N_MTB 5
#define N_TRACK 5
#define N_WEIGHT 4
static const uint8_t k_line_pct[N_LINE] = { 115, 130, 140, 150, 165, 180, 210 };
static const uint8_t k_para_pct[N_PARA] = { 0, 20, 33, 50, 80 };
static const uint8_t k_margin_px[N_MARGIN] = { 12, 20, 30, 40, 52, 64, 80 };
static const uint8_t k_mtb_px[N_MTB] = { 0, 12, 24, 40, 60 };
static const int8_t k_track_px[N_TRACK] = { -1, 0, 1, 2, 3 };
static const uint8_t k_weight_add[N_WEIGHT] = { 0, 8, 16, 26 };  // 阅读字体额外加粗 px×100 / extra embolden of the reading font, px x100

// 阅读设置命名空间 "ajread" 的键版本：1 = 0.12.x 的键集（rf6 / an9 / fl5 / cf2 等，换键让默认生效的历史都已并入这一版）。
// 以后默认值或键变了：把 AJ_READ_SCHEMA 加 1，并在 migrate_read 里写那一步（老用户改过的值保留）。见 docs/NVS-KEYS.md。
// Key version of the "ajread" namespace: 1 = the 0.12.x key set (rf6 / an9 / fl5 / cf2 ..., all earlier "rename the key"
// history is folded into this version). When a default or a key changes later: bump AJ_READ_SCHEMA by one and write that
// step in migrate_read (values the user changed are kept). See docs/NVS-KEYS.md.
#define AJ_READ_SCHEMA 1
static void migrate_read(nvs_handle_t h, int from, int to, bool existing) {
    (void)h; (void)from; (void)to; (void)existing;  // 现在没有要迁的 / nothing to migrate yet
}

static void put_u8(const char* key, uint8_t v) {
    ajie_rel_nvs_guard();
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    esp_err_t e = nvs_set_u8(h, key, v);
    if (e == ESP_ERR_NVS_NOT_ENOUGH_SPACE || e == ESP_ERR_NVS_PAGE_FULL || e == ESP_ERR_NVS_NO_FREE_PAGES) {
        (void)ajie_rel_nvs_cleanup();
        e = nvs_set_u8(h, key, v);
    }
    if (e == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

/* ---- 逐书排版 / Per-book typesetting ----
 * 每本书可以有一份独立的排版（行距、边距、段距、缩进、辅助线、页脚项），按书路径哈希存在 NVS 命名空间
 * "ajbook"（8 字节一条）。打开书时 aj_rx_book_bind 先读全局偏好，再用本书那份覆盖；本书有独立排版时，设置里的改动只写本书，
 * 不动全局。“设为新书默认”把当前值写回全局并去掉本书那份。
 * Each book can carry its own typesetting (line pitch, margin, paragraph gap, indent, guides, footer items),
 * stored by path hash in NVS namespace "ajbook" (8 bytes each). aj_rx_book_bind reads the global prefs and then overlays
 * the book's own; while a book has one, sheet changes write only the book and leave the globals alone. "Set as new-book
 * default" writes the live values back to the globals and drops the book's copy. */
#define BOOK_NS "ajbook"
// v1 是旧的 8 字节（行距/边距/段距档为 3 档）；v2 共 16 字节，档位扩展并带上新选项。
// v1 is the old 8 bytes (3-step line/margin/paragraph); v2 is 16 bytes with the extended steps and the new options.
typedef struct { uint8_t ver, line, margin, para, indent, guide, status, reserved, mtb, track, flags, weight, pad[4]; } book_cfg_t;
#define BF_JUSTIFY 1
#define BF_KINSOKU 2
#define BF_HANG 4
#define BF_AUTOSPACE 8
#define BF_AUTOFMT 16
#define BF_SWIPE 32
#define BF_NOWIDOW 64  // 反向存（旧记录没有此位 = 开）/ stored inverted (old records lack it = on)
static bool s_book_ovr;
static char s_book_key[12];

static void book_make_key(const char* path, char key[12]) {
    uint32_t h = 2166136261u;
    for (const char* p = path; *p; ++p) { h ^= (uint8_t)*p; h *= 16777619u; }
    snprintf(key, 12, "b%08lx", (unsigned long)h);
}
static void book_save(void) {
    if (!s_book_key[0]) return;
    const book_cfg_t c = { 2, s_line, s_margin, s_para, s_indent, s_guide, s_status, (uint8_t)(0x80 | s_bg), s_mtb, s_track,
                           (uint8_t)((s_justify ? BF_JUSTIFY : 0) | (s_kinsoku ? BF_KINSOKU : 0) | (s_hang ? BF_HANG : 0) |
                                     (s_autospace ? BF_AUTOSPACE : 0) | (s_autofmt ? BF_AUTOFMT : 0) | (s_swipe ? BF_SWIPE : 0) | (s_widow ? 0 : BF_NOWIDOW)),
                           s_weight, { (uint8_t)(0x80 | s_remain), 0, 0, 0 } };
    nvs_handle_t h;
    if (ajie_user_nvs_open_ext(BOOK_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, s_book_key, &c, sizeof(c));
    nvs_commit(h);
    nvs_close(h);
}
// 书被删/改名/覆盖：清掉它的逐书排版与阅读计划（book_progress_forget 的钩子，可能在 HTTP 线程里调用，只碰 NVS）。
// A book was deleted/renamed/overwritten: drop its per-book typesetting and reading plan (hook of book_progress_forget; may run on
// the HTTP thread, so it only touches NVS).
static void rx_forget_book(const char* path) {
    char key[12];
    book_make_key(path, key);
    nvs_handle_t h;
    if (ajie_user_nvs_open_ext(BOOK_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_erase_key(h, key) == ESP_OK) nvs_commit(h);
        nvs_close(h);
    }
    aj_plan_forget(path);
}
static void book_erase(void) {
    if (!s_book_key[0]) return;
    nvs_handle_t h;
    if (ajie_user_nvs_open_ext(BOOK_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_key(h, s_book_key);
    nvs_commit(h);
    nvs_close(h);
}
// 排版类偏好的写入：本书有独立排版就写本书，否则写全局。/ Layout-type prefs: write the book's copy when it has one, else the globals.
static void put_layout(const char* key, uint8_t v) {
    if (s_book_ovr) book_save();
    else put_u8(key, v);
}

/* ---- 点击分区（九宫格）/ Tap zones (3x3 grid) ---- */
#define TZ_N 9
static uint8_t s_tz[TZ_N];
static void tz_defaults(void) {
    static const uint8_t k[TZ_N] = { AJ_RX_TZ_PREV, AJ_RX_TZ_MENU, AJ_RX_TZ_NEXT, AJ_RX_TZ_PREV, AJ_RX_TZ_MENU, AJ_RX_TZ_NEXT,
                                     AJ_RX_TZ_PREV, AJ_RX_TZ_MENU, AJ_RX_TZ_NEXT };
    memcpy(s_tz, k, sizeof(s_tz));
}
static void tz_save(void) {
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "tz", s_tz, sizeof(s_tz));
    nvs_commit(h);
    nvs_close(h);
}

void aj_rx_register_forget_hook(void) { book_progress_set_forget_hook(rx_forget_book); }

void aj_rx_prefs_load(void) {
    book_progress_set_forget_hook(rx_forget_book);
    // 多用户：先回默认值，新用户没存过的项不沿用上一位用户的。/ Multi-user: reset to defaults first so a new user
    // never inherits the previous user's unsaved items.
    s_status = AJ_RX_ST_DEFAULT; s_guide = AJ_RX_GUIDE_OFF;
    s_line = 3; s_margin = 3; s_para = 2; s_indent = 2; s_anim = 0; s_flash = 2;
    s_remain = 1; s_swipe = 0; s_widow = 1;
    s_mtb = 0; s_track = 1; s_weight = 0; s_justify = 0; s_kinsoku = 1; s_hang = 0; s_autospace = 0; s_autofmt = 1;
    s_refresh = AJ_RX_RF_TEXT; s_chflash = 0; s_bg = 0;
    s_ring_stale = true;  // 边框缓存下次画页时在绘制锁里重建，这里不无锁释放 / the border cache is rebuilt under the draw lock on the next paint; no unlocked free here
    s_book_ovr = false; s_book_key[0] = 0;
    tz_defaults();
    nvs_handle_t h;
    {
        nvs_handle_t sh;
        if (ajie_user_nvs_open(NS, NVS_READWRITE, &sh) == ESP_OK) {
            ajie_nvs_schema_run(sh, AJ_READ_SCHEMA, migrate_read, true);
            nvs_close(sh);
        }
    }
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t v;
    {
        uint8_t tz[TZ_N];
        size_t tn = sizeof(tz);
        if (nvs_get_blob(h, "tz", tz, &tn) == ESP_OK && tn == sizeof(tz)) {
            bool ok = true;
            for (int i = 0; i < TZ_N; ++i) if (tz[i] >= AJ_RX_TZ_COUNT) ok = false;
            if (ok) memcpy(s_tz, tz, sizeof(s_tz));
        }
    }
    // "st2" 带进度条和页眉位；老 "st" 没有进度条位，迁移时补上（以前进度条总是显示）。
    // "st2" carries the track and header bits; the old "st" lacked the track bit, so migration adds it (it was always shown).
    if (nvs_get_u8(h, "st2", &v) == ESP_OK) s_status = v & AJ_RX_ST_ALL;
    else if (nvs_get_u8(h, "st", &v) == ESP_OK) s_status = (uint8_t)((v & AJ_RX_ST_FOOTER) | AJ_RX_ST_BAR);
    if (nvs_get_u8(h, "gl", &v) == ESP_OK && v < AJ_RX_GUIDE_COUNT) s_guide = v;
    // 老的三档键先迁移（0/1/2 → 新表里的对应档），新键（"ls2" 等）覆盖。/ Migrate the old 3-step keys first, then the new keys override.
    if (nvs_get_u8(h, "ls", &v) == ESP_OK && v < 3) s_line = (uint8_t)(1 + 2 * v);       // 130/150/180
    if (nvs_get_u8(h, "mg", &v) == ESP_OK && v < 3) s_margin = (uint8_t)(1 + 2 * v);     // 20/40/64
    if (nvs_get_u8(h, "ps", &v) == ESP_OK && v < 3) s_para = (uint8_t)(v == 0 ? 0 : v == 1 ? 2 : 4);  // 0/33/70
    if (nvs_get_u8(h, "in", &v) == ESP_OK) s_indent = v ? 2 : 0;
    if (nvs_get_u8(h, "ls2", &v) == ESP_OK && v < N_LINE) s_line = v;
    if (nvs_get_u8(h, "mg2", &v) == ESP_OK && v < N_MARGIN) s_margin = v;
    if (nvs_get_u8(h, "ps2", &v) == ESP_OK && v < N_PARA) s_para = v;
    if (nvs_get_u8(h, "iem", &v) == ESP_OK && v < 4) s_indent = v;
    if (nvs_get_u8(h, "mtb", &v) == ESP_OK && v < N_MTB) s_mtb = v;
    if (nvs_get_u8(h, "trk", &v) == ESP_OK && v < N_TRACK) s_track = v;
    if (nvs_get_u8(h, "wgt", &v) == ESP_OK && v < N_WEIGHT) s_weight = v;
    if (nvs_get_u8(h, "jst", &v) == ESP_OK) s_justify = v != 0;
    if (nvs_get_u8(h, "ksk", &v) == ESP_OK) s_kinsoku = v != 0;
    if (nvs_get_u8(h, "hng", &v) == ESP_OK) s_hang = v != 0;
    if (nvs_get_u8(h, "asp", &v) == ESP_OK) s_autospace = v != 0;
    if (nvs_get_u8(h, "afm", &v) == ESP_OK) s_autofmt = v != 0;
    if (nvs_get_u8(h, "wdw", &v) == ESP_OK) s_widow = v != 0;
    // 新键 "an5"：0 关 1 滑动·快（默认）2 滑动·标准 3 仿真·快 4 仿真·标准；老 "an4"/"an3" 含义不同，不沿用（升级后默认改成滑动）。
    // New key "an5": 0 off, 1 slide fast (default), 2 slide standard, 3 curl fast, 4 curl standard; the old "an4"/"an3"
    // meant something else and are not carried over (upgrading lands on the slide default).
    // 新键 "an9"：多了“水波纹”（默认），老 "an5" 含义不同不沿用。/ New key "an9" adds the ripple (default); the old "an5" meant something else.
    if (nvs_get_u8(h, "an9", &v) == ESP_OK && v < ANIM_STEPS) s_anim = v;
    // 新键 "rf6"：多了“先快后精”（默认）；老 "rf" 的默认是灰阶平滑，不沿用。/ New key "rf6" adds the quick-then-refine mode (default); the old "rf" defaulted to smooth gray and is not carried over.
    if (nvs_get_u8(h, "rf6", &v) == ESP_OK && v < AJ_RX_RF_COUNT) {
        // 合并成两档：灰阶平滑 / 每页全刷 → 柔和（GRAY）；清晰文字 / 极速 / 先快后精 → 清晰（TEXT）。旧的实现代码保留，不再从设置里选到。
        // Merged into two steps: smooth gray / flash-every-page -> Soft (GRAY); crisp / fast / quick -> Crisp (TEXT). The old code stays but cannot be picked from settings.
        s_refresh = (v == AJ_RX_RF_GRAY || v == AJ_RX_RF_FLASH) ? AJ_RX_RF_GRAY : AJ_RX_RF_TEXT;
    }
    if (nvs_get_u8(h, "rmn", &v) == ESP_OK && v < 4) s_remain = v;
    if (nvs_get_u8(h, "swp", &v) == ESP_OK) s_swipe = v != 0;
    if (nvs_get_u8(h, "cf2", &v) == ESP_OK) s_chflash = v != 0;
    if (nvs_get_u8(h, "bg", &v) == ESP_OK && v < BG_STYLES) s_bg = v;
    if (nvs_get_u8(h, "fl5", &v) == ESP_OK && v < FLASH_STEPS) s_flash = v;
    nvs_close(h);
}

void aj_rx_book_bind(const char* path) {
    aj_rx_prefs_load();  // 先回到全局偏好 / back to the global prefs first
    if (!path || !path[0]) return;
    book_make_key(path, s_book_key);
    nvs_handle_t h;
    if (ajie_user_nvs_open_ext(BOOK_NS, NVS_READONLY, &h) != ESP_OK) return;
    book_cfg_t c;
    memset(&c, 0, sizeof(c));
    size_t n = sizeof(c);
    if (nvs_get_blob(h, s_book_key, &c, &n) == ESP_OK && (n == 8 || n == sizeof(c)) && (c.ver == 1 || c.ver == 2) &&
        c.guide < AJ_RX_GUIDE_COUNT) {
        if (c.ver == 1 && c.line < 3 && c.margin < 3 && c.para < 3) {
            s_line = (uint8_t)(1 + 2 * c.line); s_margin = (uint8_t)(1 + 2 * c.margin);
            s_para = (uint8_t)(c.para == 0 ? 0 : c.para == 1 ? 2 : 4); s_indent = c.indent ? 2 : 0;
            s_book_ovr = true;
        } else if (c.ver == 2 && c.line < N_LINE && c.margin < N_MARGIN && c.para < N_PARA && c.indent < 4 && c.mtb < N_MTB &&
                   c.track < N_TRACK && c.weight < N_WEIGHT) {
            s_line = c.line; s_margin = c.margin; s_para = c.para; s_indent = c.indent; s_mtb = c.mtb; s_track = c.track;
            s_weight = c.weight; s_justify = (c.flags & BF_JUSTIFY) != 0; s_kinsoku = (c.flags & BF_KINSOKU) != 0;
            s_hang = (c.flags & BF_HANG) != 0; s_autospace = (c.flags & BF_AUTOSPACE) != 0; s_autofmt = (c.flags & BF_AUTOFMT) != 0;
            s_swipe = (c.flags & BF_SWIPE) != 0;
            s_widow = (c.flags & BF_NOWIDOW) == 0;
            if ((c.pad[0] & 0x80) && (c.pad[0] & 0x7f) < 4) s_remain = c.pad[0] & 0x7f;  // 老记录无此位，沿用全局 / old records lack the bit and keep the global
            s_book_ovr = true;
        }
        if (s_book_ovr) {
            s_guide = c.guide;
            s_status = c.status & AJ_RX_ST_ALL;
            // 保留字节高位 = 记过背景；老记录是 0，沿用全局背景。/ High bit of the reserved byte = a background was saved; old records are 0 and keep the global one.
            if ((c.reserved & 0x80) && (c.reserved & 0x7f) < BG_STYLES) s_bg = c.reserved & 0x7f;
        }
    }
    nvs_close(h);
}
bool aj_rx_book_custom(void) { return s_book_ovr; }
int aj_rx_tz_action(int col, int row) {
    if (col < 0 || col > 2 || row < 0 || row > 2) return AJ_RX_TZ_NONE;
    return s_tz[row * 3 + col];
}

uint8_t aj_rx_status_mask(void) { return s_status; }
void aj_rx_toggle_status(uint8_t bit) {
    s_status ^= bit;
    put_layout("st2", s_status);
}
bool aj_rx_footer_on(void) { return (s_status & AJ_RX_ST_FOOTER) != 0; }
bool aj_rx_header_on(void) { return (s_status & AJ_RX_ST_HEADER) != 0; }
aj_rx_guide_t aj_rx_guide(void) { return (aj_rx_guide_t)s_guide; }
void aj_rx_cycle_guide(void) {
    s_guide = (uint8_t)((s_guide + 1) % AJ_RX_GUIDE_COUNT);
    put_layout("gl", s_guide);
}
const char* aj_rx_guide_name(aj_rx_guide_t g) {
    static const char* const k[] = { "关", "实线", "虚线", "点线" };
    return g < AJ_RX_GUIDE_COUNT ? k[g] : k[0];
}
aj_rx_anim_t aj_rx_anim(void) {
    return s_anim == 0 ? AJ_RX_ANIM_OFF : s_anim == 1 ? AJ_RX_ANIM_RIPPLE : s_anim <= 3 ? AJ_RX_ANIM_SLIDE : s_anim <= 5 ? AJ_RX_ANIM_CURL : AJ_RX_ANIM_WIPE;
}
bool aj_rx_anim_fast(void) { return s_anim == 1 || s_anim == 2 || s_anim == 4 || s_anim >= 6; }
int aj_rx_wipe_kind(void) { return s_anim >= 6 ? s_anim - 6 : -1; }
int aj_rx_remain_mode(void) { return s_remain; }
bool aj_rx_swipe_only(void) { return s_swipe != 0; }
aj_rx_refresh_t aj_rx_refresh(void) { return (aj_rx_refresh_t)s_refresh; }
void aj_rx_cycle_refresh(void) {
    // 两档来回切：清晰（纯黑白，快）⇄ 柔和（灰阶，抗锯齿）。/ Toggle between Crisp (pure black and white, fast) and Soft (gray, antialiased).
    s_refresh = s_refresh == AJ_RX_RF_TEXT ? AJ_RX_RF_GRAY : AJ_RX_RF_TEXT;
    put_u8("rf6", s_refresh);
}
const char* aj_rx_refresh_name(aj_rx_refresh_t m) {
    (void)m;
    return (m == AJ_RX_RF_GRAY || m == AJ_RX_RF_FLASH) ? "柔和（灰阶，抗锯齿）" : "清晰（纯黑白，快）";
}
const char* aj_rx_refresh_short(aj_rx_refresh_t m) {
    return (m == AJ_RX_RF_GRAY || m == AJ_RX_RF_FLASH) ? "柔和" : "清晰";
}
bool aj_rx_refresh_binary(void) { return ajie_prefs_night() || s_refresh == AJ_RX_RF_TEXT || s_refresh == AJ_RX_RF_FAST || s_refresh == AJ_RX_RF_QUICK; }
bool aj_rx_refresh_quick(void) { return s_refresh == AJ_RX_RF_QUICK; }
bool aj_rx_chapter_flash(void) { return s_chflash != 0; }
// AJie 低电量省电：整屏刷新间隔拉长到 3 倍（至少 10 页），“从不”不变。/ AJie low-battery saving: the full-refresh
// interval grows 3x (at least 10 pages); "never" stays.
int aj_rx_flash_every(void) {
    int n = k_flash_pages[s_flash];
    // 极速的 8 帧 DU 欠驱动，残影攒得快：最多 4 页闪一次（“从不”照旧）。/ The 8-frame fast DU under-drives and ghosting
    // builds up quickly: flash at least every 4 pages ("never" stays never).
    if (s_refresh == AJ_RX_RF_FAST && n > 4) n = 4;
    // ≤20%（精简档）整屏刷新间隔 ×2（至少 8 页）；≤10%（省电）沿用 ×3。/ Lean tier (<=20%): the full-refresh interval doubles (at least 8 pages); at <=10% the 3x rule below applies.
    if (n > 0 && ajie_rel_lean() && !ajie_rel_low_power()) return n * 2 < 8 ? 8 : n * 2;
    if (n <= 0 || !ajie_rel_low_power()) return n;
    return n * 3 < 10 ? 10 : n * 3;
}
int aj_rx_line_pct(void) { return k_line_pct[s_line]; }
int aj_rx_para_pct(void) { return k_para_pct[s_para]; }
int aj_rx_margin_px(void) { return k_margin_px[s_margin]; }
int aj_rx_margin_tb_px(void) { return k_mtb_px[s_mtb]; }
bool aj_rx_indent(void) { return s_indent != 0; }
int aj_rx_indent_em(void) { return s_indent; }
int aj_rx_track_px(void) { return k_track_px[s_track]; }
int aj_rx_weight_add(void) { return k_weight_add[s_weight]; }
bool aj_rx_justify(void) { return s_justify != 0; }
bool aj_rx_kinsoku(void) { return s_kinsoku != 0; }
bool aj_rx_widow(void) { return s_widow != 0; }
bool aj_rx_hang(void) { return s_hang != 0; }
bool aj_rx_autospace(void) { return s_autospace != 0; }
bool aj_rx_autofmt(void) { return s_autofmt != 0; }

/* ---- 页脚几何 / Footer geometry ----
 * 状态行中线距底 23 px（字底约距底 14 px）；有状态行时进度条刻度顶落在 1152，只有进度条时贴底。
 * 页脚区上沿取 32 对齐（旋转后差分按 32 列对齐，分区刷新不越界）。
 * The status line's center is 23 px from the bottom (glyph bottoms ~14 px); with a status line the track's tick tops
 * land on 1152, a lone track hugs the bottom. The band top is 32-aligned (rotated diffs align to 32 columns). */
#define FT_STATUS_CY (AJ_H - 23)
static bool footer_status(void) { return (s_status & (AJ_RX_ST_FOOTER & ~AJ_RX_ST_BAR)) != 0; }
static bool footer_bar(void) { return (s_status & AJ_RX_ST_BAR) != 0; }
EpdRect aj_rx_footer_line(void) {
    const int m = aj_rx_margin_px();
    return (EpdRect){ m, FT_STATUS_CY - 20, AJ_W - 2 * m, 40 };
}
EpdRect aj_rx_footer_track(void) {
    const int m = aj_rx_margin_px();
    // 刻度占 [y-3, y+11)；有状态行时刻度底离字顶约 12 px。/ Ticks span [y-3, y+11); ~12 px above the status glyphs.
    const int y = footer_status() ? FT_STATUS_CY - 15 - 12 - 11 : AJ_H - 14 - 11;
    return (EpdRect){ m, y, AJ_W - 2 * m, 8 };
}
int aj_rx_footer_top(void) {
    if (!aj_rx_footer_on()) return AJ_H;
    int top = footer_bar() ? aj_rx_footer_track().y - 3 : FT_STATUS_CY - 15 - 4;
    return top / 32 * 32;
}
int aj_rx_body_bottom(void) {
    if (aj_rx_footer_on()) return aj_rx_footer_top() - 4;
    // 末行下方自带约半行空白，这里再加 16 px，字底距底约一个页边距。
    // The last row carries about half a line of space below its glyphs; add 16 px so glyphs end about one margin up.
    int b = AJ_H - aj_rx_margin_px() + 16;
    return b > AJ_H - 8 ? AJ_H - 8 : b;
}

int aj_rx_auto_ppm(int step) {
    static const int k[AJ_RX_AUTO_STEPS] = { 0, 3, 6, 12 };
    return step > 0 && step < AJ_RX_AUTO_STEPS ? k[step] : 0;
}

/* ---- 共用小件 / Shared bits ---- */

static int shade(void) { return aj_style() == 0 ? 6 : 0; }

static bool hit(EpdRect r, int x, int y) { return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height; }

// 居中单行，放不下就左对齐截断。/ One centered line; left-aligned and truncated when too wide.
static void text_center_fit(uint8_t* fb, int x, int w, int y, int px, const char* s, bool bold, int tone, int bg) {
    int tw = aj_text_w(px, s, bold);
    if (tw <= w) aj_text_t(fb, x + (w - tw) / 2, y, px, s, bold, tone, bg);
    else aj_text_fit_t(fb, x, y, w, px, s, bold, tone, bg);
}

// 书签丝带：矩形下端剪出 V 口。/ Bookmark ribbon: a rectangle with a V notch cut at the bottom.
static void ribbon(uint8_t* fb, int x, int y, int w, int h, uint8_t ink) {
    const int notch = w / 2;
    for (int r = 0; r < h; ++r) {
        int d = r - (h - notch);
        if (d < 0) aj_fill(fb, (EpdRect){ x, y + r, w, 1 }, ink);
        else {
            int half = (w - 2 * d - 2) / 2;
            int gap = w - 2 * (half > 0 ? half : 0);
            if (half <= 0) continue;
            aj_fill(fb, (EpdRect){ x, y + r, half, 1 }, ink);
            aj_fill(fb, (EpdRect){ x + half + gap, y + r, half, 1 }, ink);
        }
    }
}

// 书摘图标：一页纸，三行字，末行下面一道粗划线。/ Notes icon: a page with three lines and a thick underline below the last.
static void notes_icon(uint8_t* fb, int x, int y, uint8_t ink, uint8_t bg) {
    aj_fill(fb, (EpdRect){ x + 4, y + 2, 32, 36 }, ink);
    aj_fill(fb, (EpdRect){ x + 7, y + 5, 26, 30 }, bg);
    for (int i = 0; i < 3; ++i) aj_fill(fb, (EpdRect){ x + 11, y + 10 + i * 8, i == 2 ? 12 : 18, 3 }, ink);
    aj_fill(fb, (EpdRect){ x + 10, y + 31, 20, 4 }, ink);
}
// 搜索图标：放大镜（方框镜片加斜柄，方块风格）。/ Search icon: a magnifier (square lens and a slanted handle, block style).
static void find_icon(uint8_t* fb, int x, int y, uint8_t ink, uint8_t bg) {
    aj_fill(fb, (EpdRect){ x + 4, y + 4, 24, 24 }, ink);
    aj_fill(fb, (EpdRect){ x + 9, y + 9, 14, 14 }, bg);
    for (int i = 0; i < 12; ++i) aj_fill(fb, (EpdRect){ x + 24 + i, y + 24 + i, 5, 5 }, ink);
}

// 目录图标：三条短横加左侧小方块。/ Contents icon: three bars with small squares on the left.
static void toc_icon(uint8_t* fb, int x, int y, uint8_t ink) {
    for (int i = 0; i < 3; ++i) {
        aj_fill(fb, (EpdRect){ x + 3, y + 7 + i * 11, 6, 6 }, ink);
        aj_fill(fb, (EpdRect){ x + 14, y + 8 + i * 11, 24, 4 }, ink);
    }
}

/* ---- 工具栏 / Toolbar ---- */

#define TB_TOP ((EpdRect){ 16, 12, AJ_W - 32, 128 })
#define TB_COLS 4
#define TB_ROWS 3
#define TB_TILE_H 108
#define TB_GAP 10
#define TB_PANEL_H (16 + TB_ROWS * TB_TILE_H + (TB_ROWS - 1) * TB_GAP + 22)
#define TB_PANEL ((EpdRect){ 16, ((UI_BAR_TOP / 32) * 32) - TB_PANEL_H, AJ_W - 32, TB_PANEL_H })

static EpdRect tool_rect(int i) {
    EpdRect p = TB_PANEL;
    int inner = p.width - shade() - 32;
    int w = (inner - (TB_COLS - 1) * TB_GAP) / TB_COLS;
    int left = p.x + 16 + (inner - (TB_COLS * w + (TB_COLS - 1) * TB_GAP)) / 2;
    return (EpdRect){ left + (i % TB_COLS) * (w + TB_GAP), p.y + 16 + (i / TB_COLS) * (TB_TILE_H + TB_GAP), w, TB_TILE_H };
}

static void tile(uint8_t* fb, EpdRect r, int tool, const char* label, bool dark) {
    if (dark) aj_card_dark(fb, r);
    else aj_card(fb, r);
    const uint8_t ink = dark ? AJ_WHITE : AJ_INK, bg = dark ? AJ_INK : AJ_WHITE;
    const int tone = dark ? 15 : AJ_T_INK, tbg = dark ? 0 : 15;
    const int sh = shade();
    const int top = r.y + (r.height - sh - 40 - 12 - AJ_PX_TINY) / 2;
    const int ix = r.x + (r.width - sh - 40) / 2;
    switch (tool) {
        case AJ_RX_T_TOC: toc_icon(fb, ix, top, ink); break;
        case AJ_RX_T_BOOKMARK: ribbon(fb, ix + 9, top + 2, 22, 36, ink); break;
        case AJ_RX_T_NOTES: notes_icon(fb, ix, top, ink, bg); break;
        case AJ_RX_T_FIND: find_icon(fb, ix, top, ink, bg); break;
        case AJ_RX_T_SMALLER:
        case AJ_RX_T_BIGGER: {
            const char* s = tool == AJ_RX_T_SMALLER ? "A-" : "A+";
            const int px = tool == AJ_RX_T_SMALLER ? 30 : 40;
            aj_text_center_t(fb, r.x + (r.width - sh) / 2, top + (40 - px) / 2 - 2, px, s, true, tone, tbg);
            break;
        }
        case AJ_RX_T_AUTO: aj_icon(fb, ix, top, AJ_ICON_PLAY, 40, ink, bg); break;
        case AJ_RX_T_SHOT: aj_icon(fb, ix, top, AJ_ICON_PHOTO, 40, ink, bg); break;
        case AJ_RX_T_SETTINGS: aj_icon(fb, ix, top, AJ_ICON_SETTINGS, 40, ink, bg); break;
        case AJ_RX_T_SHAKE: aj_icon(fb, ix, top, AJ_ICON_SHAKE, 40, ink, bg); break;
        case AJ_RX_T_REFRESH: aj_icon(fb, ix, top, AJ_ICON_REFRESH, 40, ink, bg); break;
        default: aj_icon(fb, ix, top, AJ_ICON_LIBRARY, 40, ink, bg); break;
    }
    aj_text_center_t(fb, r.x + (r.width - sh) / 2, top + 40 + 10, AJ_PX_TINY, label, false, tone, tbg);
}

void aj_rx_draw_toolbar(uint8_t* fb, const aj_rx_state_t* st) {
    // 顶部：书名、章节、字号和页码。/ Top: title, chapter, size and page.
    EpdRect top = TB_TOP;
    aj_fill(fb, (EpdRect){ 0, 0, AJ_W, top.y + top.height + 8 }, AJ_WHITE);
    aj_card(fb, top);
    const int sh = shade();
    char right[48];
    snprintf(right, sizeof(right), aj_tr("字号 %d"), st->px);
    const int rx = top.x + top.width - sh - 24;
    aj_text_right_t(fb, rx, top.y + 20, AJ_PX_TINY, right, false, AJ_T_INK, 15);
    int rw = aj_text_w(AJ_PX_TINY, right, false);
    if (st->pages_final) snprintf(right, sizeof(right), "%d/%d · %d%%", st->page + 1, st->pages, st->pct);
    else snprintf(right, sizeof(right), "%d/… · %d%%", st->page + 1, st->pct);
    aj_text_right_t(fb, rx, top.y + 70, AJ_PX_TINY, right, false, AJ_T_INK, 15);
    int rw2 = aj_text_w(AJ_PX_TINY, right, false);
    if (rw2 > rw) rw = rw2;
    const int tx = top.x + 24, tw = rx - rw - 20 - tx;
    aj_text_fit_t(fb, tx, top.y + 16, tw, AJ_PX_BODY, st->book_title ? st->book_title : "", true, AJ_T_INK, 15);
    aj_text_fit_t(fb, tx, top.y + 70, tw, AJ_PX_TINY,
                  st->save_failed ? "进度未保存，稍后重试" : st->chapter_title ? st->chapter_title : "", false, AJ_T_INK, 15);

    // 底部：两行图标格。/ Bottom: two rows of icon tiles.
    EpdRect panel = TB_PANEL;
    // 一直清到页脚区上沿：正文排到页脚紧上方，面板下面不能露出半行字。
    // Clear down to the footer band: the body runs right above the footer, so no half line may peek below the panel.
    aj_fill(fb, (EpdRect){ 0, panel.y - 8, AJ_W, aj_rx_footer_top() - (panel.y - 8) }, AJ_WHITE);
    aj_card(fb, panel);
    char autolabel[24];
    int ppm = aj_rx_auto_ppm(st->auto_step);
    if (ppm) snprintf(autolabel, sizeof(autolabel), aj_tr("每分 %d"), ppm);
    else snprintf(autolabel, sizeof(autolabel), "自动翻页");
    const char* labels[AJ_RX_T_COUNT] = {
        "目录", st->bookmarked ? "删书签" : "加书签", "书摘", "搜索", "字号小", "字号大", autolabel,
        "阅读设置", "截图", st->shake ? "晃动 开" : "晃动 关", aj_rx_refresh_short(aj_rx_refresh()), st->direct ? "返回" : "书架",
    };
    for (int i = 0; i < AJ_RX_T_COUNT; ++i) {
        bool dark = (i == AJ_RX_T_BOOKMARK && st->bookmarked) || (i == AJ_RX_T_AUTO && ppm) || (i == AJ_RX_T_SHAKE && st->shake);
        tile(fb, tool_rect(i), i, labels[i], dark);
    }
}

void aj_rx_toolbar_bands(EpdRect* top, EpdRect* bottom) {
    const EpdRect t = TB_TOP, p = TB_PANEL;
    *top = (EpdRect){ 0, 0, AJ_W, t.y + t.height + 8 };
    *bottom = (EpdRect){ 0, p.y - 8, AJ_W, AJ_H - (p.y - 8) };
}

int aj_rx_toolbar_hit(int x, int y, EpdRect* rect) {
    for (int i = 0; i < AJ_RX_T_COUNT; ++i) {
        EpdRect r = tool_rect(i);
        if (hit(r, x, y)) { if (rect) *rect = r; return i; }
    }
    if (hit(TB_TOP, x, y) || hit(TB_PANEL, x, y)) return -2;
    return -1;
}

/* ---- 状态行 / Status line ---- */

static int draw_battery(uint8_t* fb, int xr, int cy) {
    bool chg = false;
    int pct = aj_battery_percent(&chg);
    const int w = 34, h = 16;
    EpdRect body = { xr - w - 3, cy - h / 2, w, h };
    aj_round_stroke(fb, body, 3, 2, AJ_INK);
    aj_fill(fb, (EpdRect){ body.x + w, cy - 4, 3, 8 }, AJ_INK);
    int fw = (w - 6) * (pct < 0 ? 0 : pct) / 100;
    if (fw > 0) aj_fill(fb, (EpdRect){ body.x + 3, body.y + 3, fw, h - 6 }, AJ_INK);
    char t[16];
    if (pct >= 0) snprintf(t, sizeof(t), "%s%d%%", chg ? "+" : "", pct);
    else snprintf(t, sizeof(t), "--");
    int tw = aj_text_w(AJ_PX_TINY, t, false);
    aj_text_t(fb, body.x - 8 - tw, cy - AJ_PX_TINY / 2 - 3, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    return xr - (body.x - 8 - tw);
}

void aj_rx_draw_status(uint8_t* fb, EpdRect line, const aj_rx_state_t* st) {
    const uint8_t m = s_status;
    const int cy = line.y + line.height / 2;
    const int ty = cy - AJ_PX_TINY / 2 - 3;
    const int gap = 18;
    int xr = line.x + line.width;
    if (m & AJ_RX_ST_BATTERY) xr -= draw_battery(fb, xr, cy) + gap;
    char t[40];
    int hh, mi, y, mo, d, wd;
    if ((m & AJ_RX_ST_CLOCK) && aj_local_time(&y, &mo, &d, &wd, &hh, &mi)) {
        snprintf(t, sizeof(t), "%02d:%02d", hh, mi);
        aj_text_right_t(fb, xr, ty, AJ_PX_TINY, t, true, AJ_T_INK, 15);
        xr -= aj_text_w(AJ_PX_TINY, t, true) + gap;
    }
    if (m & AJ_RX_ST_PCT) {
        snprintf(t, sizeof(t), "%d%%", st->pct);
        aj_text_right_t(fb, xr, ty, AJ_PX_TINY, t, false, AJ_T_INK, 15);
        xr -= aj_text_w(AJ_PX_TINY, t, false) + gap;
    }
    if (s_remain) {
        // 剩余提示：本章还剩几页 / 本章约几分钟 / 全书约几分钟；未知时不画。/ Remaining hint; skipped when unknown.
        const int v = s_remain == 1 ? st->remain_pages : s_remain == 2 ? st->remain_ch_min : st->remain_book_min;
        if (v >= 0 && xr - line.x > 200) {
            if (s_remain == 1) snprintf(t, sizeof(t), aj_tr("本章剩 %d 页"), v);
            else if (v >= 60) snprintf(t, sizeof(t), "%s %d小时%d分", s_remain == 2 ? "本章约" : "全书约", v / 60, v % 60);
            else snprintf(t, sizeof(t), "%s %d 分", s_remain == 2 ? "本章约" : "全书约", v);
            aj_text_right_t(fb, xr, ty, AJ_PX_TINY, t, false, AJ_T_INK, 15);
            xr -= aj_text_w(AJ_PX_TINY, t, false) + gap;
        }
    }
    if (m & AJ_RX_ST_PAGE) {
        if (st->pages_final) snprintf(t, sizeof(t), "%d/%d", st->page + 1, st->pages);
        else snprintf(t, sizeof(t), "%d/…", st->page + 1);
        aj_text_right_t(fb, xr, ty, AJ_PX_TINY, t, false, AJ_T_INK, 15);
        xr -= aj_text_w(AJ_PX_TINY, t, false) + gap;
    }
    int ppm = aj_rx_auto_ppm(st->auto_step);
    if (ppm) {
        // 自动翻页标记：黑底小签。/ Auto-turn mark: a small black tag.
        snprintf(t, sizeof(t), aj_tr("自动 %d"), ppm);
        int w = aj_text_w(AJ_PX_TINY, t, true) + 20;
        EpdRect chip = { xr - w, cy - 15, w, 30 };
        aj_round_fill(fb, chip, 8, AJ_INK);
        aj_text_t(fb, chip.x + 10, ty, AJ_PX_TINY, t, true, 15, 0);
        xr -= w + gap;
    }
    const char* left = st->save_failed ? "进度未保存，稍后重试" : st->plan ? st->plan :
                       (m & AJ_RX_ST_CHAPTER) ? st->chapter_title : NULL;
    if (left && left[0] && xr - line.x > 40) aj_text_fit_t(fb, line.x, ty, xr - line.x, AJ_PX_TINY, left, false, AJ_T_INK, 15);
}

/* ---- 页眉 / Header ---- */

void aj_rx_draw_header(uint8_t* fb, EpdRect line, const aj_rx_state_t* st) {
    const int ty = line.y + (line.height - AJ_PX_TINY) / 2 - 3;
    const char* book = st->book_title ? st->book_title : "";
    const char* chap = st->chapter_title ? st->chapter_title : "";
    int left_w = line.width * 11 / 20;
    int cw = aj_text_w(AJ_PX_TINY, chap, false);
    if (cw > line.width - left_w - 24) cw = line.width - left_w - 24;
    if (cw > 0 && chap[0]) {
        aj_text_fit_t(fb, line.x + line.width - cw, ty, cw, AJ_PX_TINY, chap, false, AJ_T_INK, 15);
        left_w = line.width - cw - 24;
    } else left_w = line.width;
    if (book[0]) aj_text_fit_t(fb, line.x, ty, left_w, AJ_PX_TINY, book, true, AJ_T_INK, 15);
}

/* ---- 阅读设置面板 / Settings sheet ---- */

#define SH_ROWS 9  // 每页最多 9 行（行高 72）/ at most 9 rows per tab (72 px each)
#define SH_ROW_H 72
#define SH_H (196 + SH_ROWS * SH_ROW_H + 20 + 84 + 28)
#define SH_CARD ((EpdRect){ 24, (((UI_BAR_TOP / 32) * 32) - SH_H) / 2, AJ_W - 48, SH_H })
static uint8_t s_tab;  // 0 显示 1 排版 2 版式 3 翻页 4 功能 / 0 display 1 layout 2 format 3 turning 4 more
static int s_plan_days;
void aj_rx_sheet_set_plan(int days) { s_plan_days = days; }

// 页脚预设：沉浸 / 仅页码 / 仅百分比 / 时间+进度 / 完整。/ Footer presets: immersive, page, percent, clock+progress, full.
static const uint8_t k_presets[] = {
    0, AJ_RX_ST_PAGE, AJ_RX_ST_PCT, AJ_RX_ST_CLOCK | AJ_RX_ST_PCT | AJ_RX_ST_BAR, AJ_RX_ST_FOOTER,
};
static const char* const k_preset_names[] = { "沉浸", "仅页码", "仅百分比", "时间+进度", "完整" };
#define PRESETS ((int)(sizeof(k_presets) / sizeof(k_presets[0])))
static int preset_index(void) {
    for (int i = 0; i < PRESETS; ++i) if ((s_status & AJ_RX_ST_FOOTER) == k_presets[i]) return i;
    return -1;
}

static const char* const k_bg_names[BG_STYLES] = { "白底", "方格·浅", "方格·中", "方格·深", "边框·浅", "边框·中", "边框·深" };

#define SH_TABS 5
static int tab_first(int tab) {
    static const int k[SH_TABS] = { AJ_RX_S_PRESET, AJ_RX_S_LINE, AJ_RX_S_AUTOFMT, AJ_RX_S_REFRESH, AJ_RX_S_VERT };
    return k[tab];
}
static int tab_end(int tab) {
    static const int k[SH_TABS] = { AJ_RX_S_LINE, AJ_RX_S_AUTOFMT, AJ_RX_S_REFRESH, AJ_RX_S_VERT, AJ_RX_S_DONE };  // 显示页含 PRESET..REMAIN / Display tab spans PRESET..REMAIN
    return k[tab];
}
static int tab_of(int i) {
    return i >= AJ_RX_S_VERT ? 4 : i >= AJ_RX_S_REFRESH ? 3 : i >= AJ_RX_S_AUTOFMT ? 2 : i >= AJ_RX_S_LINE ? 1 : 0;
}

static EpdRect sheet_row(int i) {
    EpdRect c = SH_CARD;
    const int inner = c.width - shade();
    if (i >= AJ_RX_S_TAB_SHOW && i <= AJ_RX_S_TAB_MORE) {
        const int w = (inner - 64 - (SH_TABS - 1) * 16) / SH_TABS;
        return (EpdRect){ c.x + 32 + (i - AJ_RX_S_TAB_SHOW) * (w + 16), c.y + 100, w, 72 };
    }
    if (i == AJ_RX_S_DONE) return (EpdRect){ c.x + 40, c.y + 196 + SH_ROWS * SH_ROW_H + 20, inner - 80, 84 };
    // 行高按本页行数均分 8 行的高度，行少的页也铺满卡片。/ Rows share the height of 8; tabs with fewer rows still fill the card.
    const int tab = tab_of(i);
    const int first = tab_first(tab), n = tab_end(tab) - first, span = SH_ROWS * SH_ROW_H;
    const int y0 = c.y + 196 + (i - first) * span / n, y1 = c.y + 196 + (i - first + 1) * span / n;
    return (EpdRect){ c.x + 8, y0, inner - 16, y1 - y0 };
}

static void guide_line(uint8_t* fb, int x1, int x2, int y, aj_rx_guide_t style) {
    if (style == AJ_RX_GUIDE_SOLID) { aj_fill(fb, (EpdRect){ x1, y, x2 - x1, 2 }, AJ_INK); return; }
    const int on = style == AJ_RX_GUIDE_DASHED ? 14 : 3, off = style == AJ_RX_GUIDE_DASHED ? 8 : 6;
    for (int x = x1; x < x2; x += on + off)
        aj_fill(fb, (EpdRect){ x, y, (x + on > x2 ? x2 - x : on), style == AJ_RX_GUIDE_DOTTED ? 3 : 2 }, AJ_INK);
}

// 每行的名称、开关位（0 表示是取值项）和取值文字。/ Each row's label, switch bit (0 for a value row) and value text.
static const char* row_label(int i) {
    static const char* const names[] = {
        "页脚显示", "章节名", "页码", "全书进度", "时间", "电量", "进度条", "页眉", "剩余提示",
        "行距", "左右边距", "上下边距", "首行缩进", "段间距", "字距", "字重", "阅读辅助线",
        "自动排版（TXT）", "两端对齐", "避头尾", "悬挂标点", "中西文自动间距", "孤行寡行控制",
        "仅本书保存排版", "设为新书默认", "本书恢复默认",
        "刷新方式", "翻页动画", "整屏刷新", "换章时整屏刷新", "点击分区", "仅滑动翻页",
        "竖排（从右往左）", "简繁转换", "生词释义（英文书）", "阅读计划", "屏幕方向", "锁定触摸", "阅读背景",
    };
    return names[i - AJ_RX_S_PRESET];
}
static uint8_t row_bit(int i) {
    switch (i) {
        case AJ_RX_S_CHAPTER: return AJ_RX_ST_CHAPTER;
        case AJ_RX_S_PAGE: return AJ_RX_ST_PAGE;
        case AJ_RX_S_PCT: return AJ_RX_ST_PCT;
        case AJ_RX_S_CLOCK: return AJ_RX_ST_CLOCK;
        case AJ_RX_S_BATTERY: return AJ_RX_ST_BATTERY;
        case AJ_RX_S_BAR: return AJ_RX_ST_BAR;
        case AJ_RX_S_HEADER: return AJ_RX_ST_HEADER;
        default: return 0;
    }
}
static const char* row_value(int i) {
    static const char* const line[N_LINE] = { "极紧", "紧凑", "较紧", "标准", "较松", "宽松", "极宽" };
    static const char* const margin[N_MARGIN] = { "极窄", "窄", "较窄", "中", "较宽", "宽", "极宽" };
    static const char* const mtb[N_MTB] = { "默认", "+12", "+24", "+40", "+60" };
    static const char* const indent[4] = { "无", "1 字", "2 字", "3 字" };
    static const char* const para[N_PARA] = { "无", "小", "标准", "较大", "大" };
    static const char* const track[N_TRACK] = { "紧 -1", "标准", "+1", "+2", "+3" };
    static const char* const weight[N_WEIGHT] = { "常规", "稍粗", "较粗", "粗" };
    static const char* const anim[ANIM_STEPS] = { "关（即时出页）", "水波纹", "滑动翻页·快", "滑动翻页·标准", "仿真翻页·快", "仿真翻页·标准", "百叶窗", "中心展开", "逐行擦除", "淡入淡出", "上下推" };
    static const char* const flash[FLASH_STEPS] = { "每页", "每 4 页", "每 8 页", "每 12 页", "从不" };
    static const char* const remain[4] = { "关", "本章剩余页数", "本章剩余分钟", "全书剩余分钟" };
    switch (i) {
        case AJ_RX_S_PRESET: { int k = preset_index(); return k >= 0 ? k_preset_names[k] : "自定义"; }
        case AJ_RX_S_LINE: return line[s_line];
        case AJ_RX_S_MARGIN: return margin[s_margin];
        case AJ_RX_S_MTB: return mtb[s_mtb];
        case AJ_RX_S_INDENT: return indent[s_indent];
        case AJ_RX_S_PARA: return para[s_para];
        case AJ_RX_S_TRACK: return track[s_track];
        case AJ_RX_S_WEIGHT: return weight[s_weight];
        case AJ_RX_S_ANIM: return anim[s_anim];
        case AJ_RX_S_REFRESH: return aj_rx_refresh_name((aj_rx_refresh_t)s_refresh);
        case AJ_RX_S_FLASH: return flash[s_flash];
        case AJ_RX_S_GUIDE: return aj_rx_guide_name((aj_rx_guide_t)s_guide);
        case AJ_RX_S_ZH: return ajie_zhconv_name((aj_zh_mode_t)aj_more_zh());
        case AJ_RX_S_ROT: return aj_more_rot_name(aj_more_rot());
        case AJ_RX_S_LOCK: return "长按中键解锁";
        case AJ_RX_S_BG: return k_bg_names[s_bg];
        case AJ_RX_S_BOOKSAVE: return s_book_ovr ? "本书独立" : "跟随默认";
        case AJ_RX_S_BOOKDEF: return "点一下执行";
        case AJ_RX_S_BOOKRESET: return s_book_ovr ? "点一下执行" : "已是默认";
        case AJ_RX_S_TAPZONE: return "九宫格";
        case AJ_RX_S_REMAIN: return remain[s_remain];
        case AJ_RX_S_PLAN: {
            static char plan[24];
            if (s_plan_days) snprintf(plan, sizeof(plan), "%d 天读完", s_plan_days);
            else snprintf(plan, sizeof(plan), "关");
            return plan;
        }
        default: return NULL;
    }
}

void aj_rx_sheet_reset(void) { s_tab = 0; }
EpdRect aj_rx_sheet_rect(void) { return SH_CARD; }

void aj_rx_draw_sheet(uint8_t* fb) {
    EpdRect c = SH_CARD;
    aj_card(fb, c);
    aj_text_t(fb, c.x + 32, c.y + 30, AJ_PX_H2, "阅读设置", true, AJ_T_INK, 15);
    aj_text_right_t(fb, c.x + c.width - shade() - 32, c.y + 42, AJ_PX_TINY,
                    s_tab == 4 ? "竖排/简繁/释义改了自动重排" : s_tab == 3 ? "清晰更快，柔和字边更顺" :
                    s_tab == 2 ? "TXT 自动排版只对 TXT 生效" :
                    s_tab ? "改了自动重排，位置不变" : "页脚全关即沉浸阅读",
                    false, AJ_T_INK, 15);
    aj_button(fb, sheet_row(AJ_RX_S_TAB_SHOW), "显示", s_tab == 0);
    aj_button(fb, sheet_row(AJ_RX_S_TAB_TYPE), "排版", s_tab == 1);
    aj_button(fb, sheet_row(AJ_RX_S_TAB_FMT), "版式", s_tab == 2);
    aj_button(fb, sheet_row(AJ_RX_S_TAB_TURN), "翻页", s_tab == 3);
    aj_button(fb, sheet_row(AJ_RX_S_TAB_MORE), "功能", s_tab == 4);
    const int first = tab_first(s_tab), end = tab_end(s_tab);
    for (int i = first; i < end; ++i) {
        EpdRect r = sheet_row(i);
        const int cy = r.y + r.height / 2;
        aj_text_t(fb, r.x + 24, cy - AJ_PX_BODY / 2 - 4, AJ_PX_BODY, row_label(i), false, AJ_T_INK, 15);
        const int xr = r.x + r.width - 24;
        uint8_t bit = row_bit(i);
        if (bit) aj_switch(fb, xr, cy, (s_status & bit) != 0);
        else if (i == AJ_RX_S_AUTOFMT) aj_switch(fb, xr, cy, s_autofmt != 0);
        else if (i == AJ_RX_S_JUSTIFY) aj_switch(fb, xr, cy, s_justify != 0);
        else if (i == AJ_RX_S_KINSOKU) aj_switch(fb, xr, cy, s_kinsoku != 0);
        else if (i == AJ_RX_S_HANG) aj_switch(fb, xr, cy, s_hang != 0);
        else if (i == AJ_RX_S_AUTOSPACE) aj_switch(fb, xr, cy, s_autospace != 0);
        else if (i == AJ_RX_S_WIDOW) aj_switch(fb, xr, cy, s_widow != 0);
        else if (i == AJ_RX_S_VERT) aj_switch(fb, xr, cy, aj_more_vertical());
        else if (i == AJ_RX_S_GLOSS) aj_switch(fb, xr, cy, aj_more_gloss());
        else if (i == AJ_RX_S_CHFLASH) aj_switch(fb, xr, cy, s_chflash != 0);
        else if (i == AJ_RX_S_SWIPEONLY) aj_switch(fb, xr, cy, s_swipe != 0);
        else {
            const char* v = row_value(i);
            aj_text_right_t(fb, xr, cy - AJ_PX_SMALL / 2 - 4, AJ_PX_SMALL, v, true, AJ_T_INK, 15);
            int vx = xr - aj_text_w(AJ_PX_SMALL, v, true) - 24;
            if (i == AJ_RX_S_GUIDE && s_guide != AJ_RX_GUIDE_OFF) guide_line(fb, vx - 120, vx, cy, (aj_rx_guide_t)s_guide);
        }
        if (i + 1 < end) aj_hline(fb, r.x + 24, r.y + r.height - 1, r.width - 48, AJ_LINE);
    }
    aj_button(fb, sheet_row(AJ_RX_S_DONE), "完成", true);
}

int aj_rx_sheet_hit(int x, int y, EpdRect* rect) {
    static const int fixed[] = { AJ_RX_S_TAB_SHOW, AJ_RX_S_TAB_TYPE, AJ_RX_S_TAB_FMT, AJ_RX_S_TAB_TURN, AJ_RX_S_TAB_MORE, AJ_RX_S_DONE };
    for (size_t k = 0; k < sizeof(fixed) / sizeof(fixed[0]); ++k) {
        EpdRect r = sheet_row(fixed[k]);
        if (hit(r, x, y)) { if (rect) *rect = r; return fixed[k]; }
    }
    for (int i = tab_first(s_tab); i < tab_end(s_tab); ++i) {
        EpdRect r = sheet_row(i);
        if (hit(r, x, y)) { if (rect) *rect = r; return i; }
    }
    return hit(SH_CARD, x, y) ? -1 : -2;
}

int aj_rx_sheet_apply(int item) {
    switch (item) {
        case AJ_RX_S_DONE: return AJ_RX_SA_CLOSE;
        case AJ_RX_S_VERT: case AJ_RX_S_ZH: case AJ_RX_S_GLOSS: case AJ_RX_S_PLAN: case AJ_RX_S_ROT: case AJ_RX_S_LOCK:
        case AJ_RX_S_TAPZONE:
            return AJ_RX_SA_APP;
        case AJ_RX_S_BOOKSAVE:
            if (!s_book_key[0]) return 0;
            s_book_ovr = true;
            book_save();
            return AJ_RX_SA_SHEET;
        case AJ_RX_S_BOOKDEF:
            // 当前值写回全局，成为新书默认；本书的独立那份不再需要。/ Live values become the global defaults; the book's own copy is dropped.
            put_u8("ls2", s_line); put_u8("mg2", s_margin); put_u8("ps2", s_para); put_u8("iem", s_indent);
            put_u8("mtb", s_mtb); put_u8("trk", s_track); put_u8("wgt", s_weight); put_u8("jst", s_justify);
            put_u8("ksk", s_kinsoku); put_u8("hng", s_hang); put_u8("asp", s_autospace); put_u8("afm", s_autofmt);
            put_u8("gl", s_guide); put_u8("st2", s_status); put_u8("bg", s_bg);
            put_u8("rmn", s_remain); put_u8("swp", s_swipe); put_u8("wdw", s_widow);
            if (s_book_ovr) { book_erase(); s_book_ovr = false; }
            return AJ_RX_SA_SHEET;
        case AJ_RX_S_BOOKRESET: {
            if (!s_book_ovr) return 0;
            book_erase();
            char key[12];
            memcpy(key, s_book_key, sizeof(key));
            aj_rx_prefs_load();                      // 回全局偏好（会清掉绑定）/ back to the globals (drops the binding)
            memcpy(s_book_key, key, sizeof(key));    // 保留本书键，之后还能再“仅本书保存”/ keep the key so "book only" still works
            return AJ_RX_SA_SHEET | AJ_RX_SA_LAYOUT | AJ_RX_SA_FOOTER;
        }
        case AJ_RX_S_TAB_SHOW: case AJ_RX_S_TAB_TYPE: case AJ_RX_S_TAB_FMT: case AJ_RX_S_TAB_TURN: case AJ_RX_S_TAB_MORE: {
            uint8_t tab = (uint8_t)(item - AJ_RX_S_TAB_SHOW);
            if (tab == s_tab) return 0;
            s_tab = tab;
            return AJ_RX_SA_SHEET;
        }
        case AJ_RX_S_PRESET: {
            int k = preset_index();
            k = (k + 1) % PRESETS;
            s_status = (uint8_t)((s_status & ~AJ_RX_ST_FOOTER) | k_presets[k]);
            put_layout("st2", s_status);
            return AJ_RX_SA_SHEET | AJ_RX_SA_FOOTER;
        }
        case AJ_RX_S_LINE: s_line = (uint8_t)((s_line + 1) % N_LINE); put_layout("ls2", s_line); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_MARGIN: s_margin = (uint8_t)((s_margin + 1) % N_MARGIN); put_layout("mg2", s_margin); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_MTB: s_mtb = (uint8_t)((s_mtb + 1) % N_MTB); put_layout("mtb", s_mtb); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_PARA: s_para = (uint8_t)((s_para + 1) % N_PARA); put_layout("ps2", s_para); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_INDENT: s_indent = (uint8_t)((s_indent + 1) % 4); put_layout("iem", s_indent); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_TRACK: s_track = (uint8_t)((s_track + 1) % N_TRACK); put_layout("trk", s_track); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_WEIGHT: s_weight = (uint8_t)((s_weight + 1) % N_WEIGHT); put_layout("wgt", s_weight); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_REMAIN: s_remain = (uint8_t)((s_remain + 1) % 4); put_layout("rmn", s_remain); return AJ_RX_SA_FOOTER;
        case AJ_RX_S_SWIPEONLY: s_swipe = !s_swipe; put_layout("swp", s_swipe); return 0;
        case AJ_RX_S_AUTOFMT: s_autofmt = !s_autofmt; put_layout("afm", s_autofmt); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_JUSTIFY: s_justify = !s_justify; put_layout("jst", s_justify); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_KINSOKU: s_kinsoku = !s_kinsoku; put_layout("ksk", s_kinsoku); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_HANG: s_hang = !s_hang; put_layout("hng", s_hang); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_AUTOSPACE: s_autospace = !s_autospace; put_layout("asp", s_autospace); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_WIDOW: s_widow = !s_widow; put_layout("wdw", s_widow); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_ANIM: s_anim = (uint8_t)((s_anim + 1) % ANIM_STEPS); put_u8("an9", s_anim); return 0;
        case AJ_RX_S_REFRESH: aj_rx_cycle_refresh(); return AJ_RX_SA_REPAINT;
        case AJ_RX_S_CHFLASH: s_chflash = !s_chflash; put_u8("cf2", s_chflash); return 0;
        case AJ_RX_S_FLASH: s_flash = (uint8_t)((s_flash + 1) % FLASH_STEPS); put_u8("fl5", s_flash); return 0;
        case AJ_RX_S_GUIDE: aj_rx_cycle_guide(); return AJ_RX_SA_LAYOUT;
        case AJ_RX_S_BG:
            s_bg = (uint8_t)((s_bg + 1) % BG_STYLES);
            put_layout("bg", s_bg);
            s_ring_stale = true;  // 下一次画页时在绘制锁里重建，这里不动缓存 / rebuilt under the draw lock on the next paint; the cache is not touched here
            return AJ_RX_SA_PAGE;
        default: {
            uint8_t bit = row_bit(item);
            if (!bit) return 0;
            aj_rx_toggle_status(bit);
            // 预设名可能跟着变，整张面板重画。/ The preset name may change too; redraw the whole sheet.
            return AJ_RX_SA_SHEET | AJ_RX_SA_FOOTER;
        }
    }
}

/* ---- 点击分区编辑卡 / Tap-zone editor card ---- */

#define TZ_CARD_H 744
static EpdRect tz_card(void) { return (EpdRect){ 24, (((UI_BAR_TOP / 32) * 32) - TZ_CARD_H) / 2, AJ_W - 48, TZ_CARD_H }; }
EpdRect aj_rx_tz_rect(void) { return tz_card(); }
static EpdRect tz_cell(int i) {
    EpdRect c = tz_card();
    const int inner = c.width - shade();
    const int gap = 12, w = (inner - 64 - 2 * gap) / 3, h = 150;
    return (EpdRect){ c.x + 32 + (i % 3) * (w + gap), c.y + 150 + (i / 3) * (h + gap), w, h };
}
static EpdRect tz_button(int slot) {  // 0 恢复默认 1 完成 / 0 reset, 1 done
    EpdRect c = tz_card();
    const int inner = c.width - shade();
    const int w = (inner - 80 - 24) / 2;
    return (EpdRect){ c.x + 40 + slot * (w + 24), c.y + TZ_CARD_H - 120, w, 84 };
}
void aj_rx_tz_draw(uint8_t* fb) {
    EpdRect c = tz_card();
    aj_card(fb, c);
    aj_text_t(fb, c.x + 32, c.y + 30, AJ_PX_H2, "点击分区", true, AJ_T_INK, 15);
    aj_text_right_t(fb, c.x + c.width - shade() - 32, c.y + 42, AJ_PX_TINY, "点格子换动作", false, AJ_T_INK, 15);
    aj_text_t(fb, c.x + 32, c.y + 100, AJ_PX_TINY, "屏幕分成九格；竖排书左右自动对调", false, AJ_T_INK, 15);
    static const char* const names[AJ_RX_TZ_COUNT] = { "无", "上一页", "下一页", "菜单" };
    for (int i = 0; i < TZ_N; ++i) {
        EpdRect r = tz_cell(i);
        const int a = s_tz[i];
        if (a == AJ_RX_TZ_NONE) {
            aj_card(fb, r);
            aj_text_center_t(fb, r.x + r.width / 2, r.y + r.height / 2 - AJ_PX_BODY / 2 - 2, AJ_PX_BODY, names[a], false, AJ_T_INK, 15);
        } else {
            aj_button(fb, r, names[a], a == AJ_RX_TZ_MENU);
        }
    }
    aj_button(fb, tz_button(0), "恢复默认", false);
    aj_button(fb, tz_button(1), "完成", true);
}
int aj_rx_tz_hit(int x, int y, EpdRect* rect) {
    for (int i = 0; i < TZ_N; ++i) {
        EpdRect r = tz_cell(i);
        if (hit(r, x, y)) { if (rect) *rect = r; return i; }
    }
    for (int b = 0; b < 2; ++b) {
        EpdRect r = tz_button(b);
        if (hit(r, x, y)) { if (rect) *rect = r; return 9 + b; }
    }
    return hit(tz_card(), x, y) ? -1 : -2;
}
void aj_rx_tz_apply(int item) {
    if (item >= 0 && item < TZ_N) {
        s_tz[item] = (uint8_t)((s_tz[item] + 1) % AJ_RX_TZ_COUNT);
        tz_save();
    } else if (item == 9) {
        tz_defaults();
        tz_save();
    }
}

/* ---- 注释卡 / Footnote card ---- */

EpdRect aj_rx_note_rect(void) { return (EpdRect){ 24, (((UI_BAR_TOP / 32) * 32) - 560 - 40), AJ_W - 48, 560 }; }
void aj_rx_draw_note(uint8_t* fb, const char* text) {
    EpdRect c = aj_rx_note_rect();
    aj_card(fb, c);
    aj_text_t(fb, c.x + 32, c.y + 28, AJ_PX_H2, "注释", true, AJ_T_INK, 15);
    aj_text_right_t(fb, c.x + c.width - shade() - 32, c.y + 40, AJ_PX_TINY, "点任意处关闭", false, AJ_T_INK, 15);
    aj_hline(fb, c.x + 32, c.y + 92, c.width - shade() - 64, AJ_LINE);
    aj_text_wrap_t(fb, c.x + 32, c.y + 112, c.width - shade() - 64, AJ_PX_BODY, AJ_PX_BODY + 14, text ? text : "", 10, false, AJ_T_INK, 15);
}

/* ---- 读完卡片 / End-of-book card ---- */

// 没有下一本时少一个按钮，卡片矮一截。/ Without a next book there is one button fewer and the card is shorter.
#define END_CARD(next) ((EpdRect){ 40, 276, AJ_W - 80, (next) ? 660 : 564 })

static EpdRect end_button(int slot) {
    EpdRect c = END_CARD(true);
    return (EpdRect){ c.x + 40, c.y + 372 + slot * 96, c.width - shade() - 80, 84 };
}

void aj_rx_draw_end(uint8_t* fb, const char* book_title, const char* next_title, bool direct) {
    EpdRect c = END_CARD(next_title != NULL);
    const int sh = shade();
    const int x = c.x + 40, w = c.width - sh - 80;
    aj_card(fb, c);
    // 顶部黑签：读完了。/ Black tag on top: finished.
    EpdRect tag = { c.x + (c.width - sh - 260) / 2, c.y + 36, 260, 84 };
    aj_card_dark(fb, tag);
    aj_text_center_t(fb, tag.x + (tag.width - sh) / 2, tag.y + (tag.height - sh - AJ_PX_H1) / 2 - 4, AJ_PX_H1, "读完了", true, 15, 0);
    int y = c.y + 148;
    const char* title = book_title && book_title[0] ? book_title : "这本书";
    if (aj_text_w(AJ_PX_BODY, title, true) <= w) {
        text_center_fit(fb, x, w, y, AJ_PX_BODY, title, true, AJ_T_INK, 15);
        y += 52;
    } else y = aj_text_wrap_t(fb, x, y, w, AJ_PX_BODY, 46, title, 2, true, AJ_T_INK, 15) + 6;
    text_center_fit(fb, x, w, y, AJ_PX_SMALL, "已记为读完 · 全书 100%", false, AJ_T_INK, 15);
    aj_hline(fb, x, c.y + 288, w, AJ_LINE);
    char line[200];
    if (next_title) snprintf(line, sizeof(line), "下一本《%s》", next_title);
    else snprintf(line, sizeof(line), "书架里的书都读完了");
    text_center_fit(fb, x, w, c.y + 314, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
    int slot = 0;
    if (next_title) aj_button(fb, end_button(slot++), "下一本", true);
    aj_button(fb, end_button(slot++), direct ? "返回" : "回书架", !next_title);
    aj_button(fb, end_button(slot), "留在这里", false);
}

// 同步冲突提示：别的设备读到更新的位置，问跳不跳。按钮位置和读完卡片的“回书架/留在这里”相同：
// 第一个按钮（AJ_RX_E_SHELF）= 跳转，第二个（AJ_RX_E_STAY）= 留在这里。
// Sync conflict prompt: another device holds a newer position; jump or stay. The buttons sit where the end card's
// "Shelf/Stay" are: the first (AJ_RX_E_SHELF) jumps, the second (AJ_RX_E_STAY) stays.
void aj_rx_draw_sync(uint8_t* fb, const char* book_title, const char* device, int remote_pct, const char* when, int local_pct) {
    EpdRect c = END_CARD(false);
    const int sh = shade();
    const int x = c.x + 40, w = c.width - sh - 80;
    aj_card(fb, c);
    EpdRect tag = { c.x + (c.width - sh - 300) / 2, c.y + 36, 300, 84 };
    aj_card_dark(fb, tag);
    aj_text_center_t(fb, tag.x + (tag.width - sh) / 2, tag.y + (tag.height - sh - AJ_PX_H1) / 2 - 4, AJ_PX_H1, "进度更新", true, 15, 0);
    int y = c.y + 148;
    const char* title = book_title && book_title[0] ? book_title : "这本书";
    if (aj_text_w(AJ_PX_BODY, title, true) <= w) {
        text_center_fit(fb, x, w, y, AJ_PX_BODY, title, true, AJ_T_INK, 15);
        y += 52;
    } else y = aj_text_wrap_t(fb, x, y, w, AJ_PX_BODY, 46, title, 2, true, AJ_T_INK, 15) + 6;
    char line[160];
    snprintf(line, sizeof(line), "%.24s 读到 %d%%", device && device[0] ? device : "其他设备", remote_pct);
    text_center_fit(fb, x, w, y, AJ_PX_BODY, line, true, AJ_T_INK, 15);
    y += 52;
    snprintf(line, sizeof(line), "%s · 本机 %d%%", when && when[0] ? when : "刚刚", local_pct);
    text_center_fit(fb, x, w, y, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
    aj_hline(fb, x, c.y + 288, w, AJ_LINE);
    text_center_fit(fb, x, w, c.y + 314, AJ_PX_SMALL, "跳到那个位置继续读吗？", false, AJ_T_INK, 15);
    aj_button(fb, end_button(0), "跳转到那里", true);
    aj_button(fb, end_button(1), "留在这里", false);
}

int aj_rx_end_hit(int x, int y, bool has_next, EpdRect* rect) {
    int slot = 0;
    for (int item = has_next ? AJ_RX_E_NEXT : AJ_RX_E_SHELF; item < AJ_RX_E_COUNT; ++item, ++slot) {
        EpdRect r = end_button(slot);
        if (hit(r, x, y)) { if (rect) *rect = r; return item; }
    }
    return hit(END_CARD(has_next), x, y) ? -1 : -2;
}

/* ---- 目录 / 书签列表 / Lists ---- */

// 从标签下铺到底栏上方 10 px，余数均摊到各行。/ From below the tabs to 10 px above the bottom bar; the remainder is spread.
EpdRect aj_rx_list_row_rect(int row) {
    const int span = UI_BAR_TOP - 10 - UI_CONTENT_TOP;
    const int y0 = UI_CONTENT_TOP + row * span / AJ_RX_LIST_ROWS, y1 = UI_CONTENT_TOP + (row + 1) * span / AJ_RX_LIST_ROWS;
    return (EpdRect){ UI_MARGIN, y0, AJ_W - 2 * UI_MARGIN, y1 - y0 - 6 };
}

EpdRect aj_rx_tab_rect(int tab) {
    const int w = (AJ_W - 2 * UI_MARGIN - (AJ_RX_TABS - 1) * 16) / AJ_RX_TABS;
    return (EpdRect){ UI_MARGIN + tab * (w + 16), 88, w, 72 };
}

void aj_rx_draw_list(uint8_t* fb, const aj_rx_list_t* l, aj_rx_row_fn row_fn, void* user) {
    const int pages = l->count ? 1 + (l->count - 1) / AJ_RX_LIST_ROWS : 1;
    char note[24];
    snprintf(note, sizeof(note), "%d/%d", l->leaf + 1, pages);
    aj_text_right_t(fb, AJ_W - UI_MARGIN, 36, AJ_PX_TINY, note, false, AJ_T_INK, 15);
    aj_text_fit_t(fb, UI_MARGIN, 24, AJ_W - 2 * UI_MARGIN - aj_text_w(AJ_PX_TINY, note, false) - 24, AJ_PX_H2,
                  l->title ? l->title : "", true, AJ_T_INK, 15);
    char tab[24], ntab[24];
    snprintf(tab, sizeof(tab), l->bookmark_count ? "书签 %d" : "书签", l->bookmark_count);
    snprintf(ntab, sizeof(ntab), l->note_count ? "书摘 %d" : "书摘", l->note_count);
    aj_button(fb, aj_rx_tab_rect(0), "目录", !l->bookmarks && !l->notes);
    aj_button(fb, aj_rx_tab_rect(1), tab, l->bookmarks && !l->notes);
    aj_button(fb, aj_rx_tab_rect(2), ntab, l->notes);
    if (!l->count) {
        aj_text_center_t(fb, AJ_W / 2, 520, AJ_PX_BODY, l->empty ? l->empty : "", false, AJ_T_INK, 15);
    }
    char main[160], sub[200], right[32];
    // 书里摘出来的字用阅读字体（系统内置字库只有界面用字）。/ Book text uses the reading font (the built-in UI font is a subset).
    ttf_scope_t scope;
    if (l->book_font) ttf_scope_begin(&scope, TTF_SLOT_READ);
    for (int row = 0; row < AJ_RX_LIST_ROWS; ++row) {
        const int i = l->leaf * AJ_RX_LIST_ROWS + row;
        if (i >= l->count) break;
        main[0] = sub[0] = right[0] = 0;
        row_fn(i, main, sizeof(main), sub, sizeof(sub), right, sizeof(right), user);
        EpdRect r = aj_rx_list_row_rect(row);
        const bool cur = i == l->current;
        const int tone = cur ? 15 : AJ_T_INK, bg = cur ? 0 : 15;
        if (cur) aj_round_fill(fb, r, aj_style() == 0 ? 0 : 12, AJ_INK);
        else aj_hline(fb, r.x, r.y + r.height + 2, r.width, AJ_LINE);
        const int rw = right[0] ? aj_text_w(AJ_PX_TINY, right, false) + 16 : 0;
        const int tx = r.x + 16, tw = r.width - 32 - rw;
        if (sub[0]) {
            // 两行字（28 + 24 加 8 间距）在行里上下居中。/ Two lines (28 + 24 plus an 8 gap) centered in the row.
            const int ty = r.y + (r.height - AJ_PX_SMALL - 8 - AJ_PX_TINY) / 2 - 4;
            aj_text_fit_t(fb, tx, ty, tw, AJ_PX_SMALL, main, true, tone, bg);
            aj_text_fit_t(fb, tx, ty + AJ_PX_SMALL + 8, r.width - 32, AJ_PX_TINY, sub, false, tone, bg);
            if (right[0]) aj_text_right_t(fb, r.x + r.width - 16, ty + 4, AJ_PX_TINY, right, false, tone, bg);
        } else {
            aj_text_fit_t(fb, tx, r.y + (r.height - AJ_PX_BODY) / 2 - 4, tw, AJ_PX_BODY, main, cur, tone, bg);
            if (right[0])
                aj_text_right_t(fb, r.x + r.width - 16, r.y + (r.height - AJ_PX_TINY) / 2 - 3, AJ_PX_TINY, right, false, tone, bg);
        }
    }
    if (l->book_font) ttf_scope_end(&scope);
    static const char* const nav[] = { "上一页", "返回阅读", "下一页" };
    for (int i = 0; i < 3; ++i) aj_button(fb, ui_bar_rect(i, 3), nav[i], false);
}

/* ---- 阅读背景 / Reading background ---- */

static const uint8_t k_bayer4[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };

int aj_rx_bg(void) { return s_bg; }

// 逻辑像素读回 4 位灰度（与 ajie_ui.c 的 map_init 同一套旋转公式）；主机预览没有帧缓冲布局，一律当白。
// Read one logical pixel back as a 4-bit gray (same rotation formulas as ajie_ui.c map_init); host previews have no such layout and read white.
static int fb_nib(const uint8_t* fb, int x, int y) {
#if defined(ESP_PLATFORM)
    const int pw = epd_width(), ph = epd_height();
    int px, py;
    switch ((int)epd_get_rotation()) {
        case EPD_ROT_PORTRAIT: px = pw - 1 - y; py = x; break;
        case EPD_ROT_INVERTED_LANDSCAPE: px = pw - 1 - x; py = ph - 1 - y; break;
        case EPD_ROT_INVERTED_PORTRAIT: px = y; py = ph - 1 - x; break;
        default: px = x; py = y; break;
    }
    if (px < 0 || py < 0 || px >= pw || py >= ph) return 15;
    const uint8_t b = fb[(size_t)py * (pw / 2) + (px >> 1)];
    return (px & 1) ? (b >> 4) : (b & 0x0F);
#else
    (void)fb; (void)x; (void)y;
    return 15;
#endif
}

// 图片边框缓存：四条边带（8 位灰度），建好后原图就释放。/ Image-border cache: four edge strips (8-bit gray); the source is freed once built.
#define BORDER_DIR "/sdcard/.ajie/borders"
#define BORDER_FILE_MAX (2u * 1024u * 1024u)
typedef struct {
    int w, h, t, tt, tb;     ///< 页面尺寸、左右带宽、上带高、下带高 / page size, side width, top and bottom height
    uint8_t* top;            ///< w × tt
    uint8_t* bottom;         ///< w × tb
    uint8_t* left;           ///< t × (h - tt - tb)
    uint8_t* right;          ///< 同上 / same
} border_ring_t;
static border_ring_t s_ring;
static int s_ring_state;     ///< 0 没试过 1 可用 2 没有可用的图（用内置边框）/ 0 untried, 1 ready, 2 no usable image (built-in frame)

void aj_rx_bg_release(void) {
    free(s_ring.top); free(s_ring.bottom); free(s_ring.left); free(s_ring.right);
    memset(&s_ring, 0, sizeof(s_ring));
    s_ring_state = 0;
}

// 档位 -> 带宽：夹在页边以内，不压正文。/ Step to strip size, clamped inside the page margin so it never touches the body.
static int border_thickness(void) {
    static const int k[3] = { 14, 24, 36 };
    int t = k[(s_bg - 4) < 0 ? 0 : (s_bg - 4) > 2 ? 2 : (s_bg - 4)];
    const int cap = aj_rx_margin_px() - 4;
    if (t > cap) t = cap;
    return t < 8 ? 8 : t;
}

static bool pick_border_file(char* out, size_t n) {
    DIR* d = opendir(BORDER_DIR);
    if (!d) return false;
    char best[96] = "";
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        const char* x = strrchr(e->d_name, '.');
        if (!x || (strcasecmp(x, ".png") && strcasecmp(x, ".jpg") && strcasecmp(x, ".jpeg"))) continue;
        if (strlen(e->d_name) >= sizeof(best)) continue;
        if (!best[0] || strcasecmp(e->d_name, best) < 0) snprintf(best, sizeof(best), "%.95s", e->d_name);
    }
    closedir(d);
    if (!best[0]) return false;
    snprintf(out, n, "%s/%s", BORDER_DIR, best);
    return true;
}

static bool border_build(int w, int h, int t, int tt, int tb) {
    char path[160];
    if (!pick_border_file(path, sizeof(path))) return false;
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= 0 || (size_t)st.st_size > BORDER_FILE_MAX) return false;
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    uint8_t* data = heap_caps_malloc((size_t)st.st_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool ok = data && fread(data, 1, (size_t)st.st_size, f) == (size_t)st.st_size;
    fclose(f);
    uint8_t* px = NULL;
    uint16_t iw = 0, ih = 0;
    if (ok) ok = book_image_decode(data, (size_t)st.st_size, 648u * 1000u, &px, &iw, &ih) && px && iw && ih;
    free(data);
    if (!ok) { free(px); return false; }
    const int mid = h - tt - tb;
    border_ring_t r = { .w = w, .h = h, .t = t, .tt = tt, .tb = tb };
    r.top = heap_caps_malloc((size_t)w * tt, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    r.bottom = heap_caps_malloc((size_t)w * tb, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    r.left = mid > 0 ? heap_caps_malloc((size_t)t * mid, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
    r.right = mid > 0 ? heap_caps_malloc((size_t)t * mid, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
    if (!r.top || !r.bottom || (mid > 0 && (!r.left || !r.right))) {
        free(r.top); free(r.bottom); free(r.left); free(r.right); free(px);
        return false;
    }
    // 把原图拉伸到整页再取四周（边框图一般就是整页形状）。/ Stretch the source to the page and keep only the edges (border art is page-shaped).
    #define SAMPLE(X, Y) px[(size_t)((int64_t)(Y) * ih / h) * iw + (size_t)((int64_t)(X) * iw / w)]
    for (int y = 0; y < tt; ++y) for (int x = 0; x < w; ++x) r.top[(size_t)y * w + x] = SAMPLE(x, y);
    for (int y = 0; y < tb; ++y) for (int x = 0; x < w; ++x) r.bottom[(size_t)y * w + x] = SAMPLE(x, h - tb + y);
    for (int y = 0; y < mid; ++y) for (int x = 0; x < t; ++x) {
        r.left[(size_t)y * t + x] = SAMPLE(x, tt + y);
        r.right[(size_t)y * t + x] = SAMPLE(w - t + x, tt + y);
    }
    #undef SAMPLE
    free(px);
    aj_rx_bg_release();
    s_ring = r;
    return true;
}

// 一条边带贴到页面：黑白刷新方式直接抖成纯黑白，灰阶方式抖到 16 级（同插图）。
// Blit one strip: binary refresh modes dither straight to black and white, gray modes dither to 16 levels (like illustrations).
static void blit_strip(uint8_t* fb, const uint8_t* src, int x0, int y0, int sw, int sh, bool binary) {
    if (!src) return;
    for (int y = 0; y < sh; ++y) {
        const uint8_t* row = src + (size_t)y * sw;
        for (int x = 0; x < sw; ++x) {
            const int v = row[x];
            const int t = k_bayer4[((y0 + y) & 3) * 4 + ((x0 + x) & 3)];
            if (binary) {
                if ((v * 16 + 8) / 256 > t) continue;      // 白 / white
                epd_draw_pixel(x0 + x, y0 + y, 0, fb);
            } else {
                const int level = (v * 15 * 16 + t * 255) / (255 * 16);
                if (level >= 15) continue;
                epd_draw_pixel(x0 + x, y0 + y, (uint8_t)(level * 17), fb);
            }
        }
    }
}

// 内置方块边框：一圈细线加四角和边中点的小方块，深档加一圈内线。全部黑色，页边以内。
// Built-in block frame: a thin line with small squares at the corners and edge midpoints; the deep step adds an inner line. All black, inside the margin.
static void draw_block_frame(uint8_t* fb, int w, int h, int level, bool footer) {
    static const int k_lw[3] = { 2, 3, 3 }, k_sq[3] = { 0, 10, 14 };
    const int m = aj_rx_margin_px();
    int i = border_thickness() / 2;
    if (i < 3) i = 3;
    const int lw = k_lw[level];
    int sq = k_sq[level];
    if (sq > m - i - 2) sq = m - i - 2;
    const int bi = footer ? 3 : i;  // 底边贴近页脚下沿，避开页脚文字 / bottom hugs the screen edge, clear of the footer text
    const int x0 = i, x1 = w - i, y0 = i, y1 = h - bi;
    aj_fill(fb, (EpdRect){ x0, y0, x1 - x0, lw }, AJ_INK);
    aj_fill(fb, (EpdRect){ x0, y1 - lw, x1 - x0, lw }, AJ_INK);
    aj_fill(fb, (EpdRect){ x0, y0, lw, y1 - y0 }, AJ_INK);
    aj_fill(fb, (EpdRect){ x1 - lw, y0, lw, y1 - y0 }, AJ_INK);
    if (level == 2 && m - i >= 14) {
        const int g = lw + 4;
        aj_fill(fb, (EpdRect){ x0 + g, y0 + g, x1 - x0 - 2 * g, 2 }, AJ_INK);
        aj_fill(fb, (EpdRect){ x0 + g, y0 + g, 2, y1 - y0 - 2 * g }, AJ_INK);
        aj_fill(fb, (EpdRect){ x1 - g - 2, y0 + g, 2, y1 - y0 - 2 * g }, AJ_INK);
        if (!footer) aj_fill(fb, (EpdRect){ x0 + g, y1 - g - 2, x1 - x0 - 2 * g, 2 }, AJ_INK);
    }
    if (sq >= 4) {
        const int cx[4] = { x0, x1 - sq, x0, x1 - sq }, cy[4] = { y0, y0, y1 - sq, y1 - sq };
        for (int k = 0; k < 4; ++k) aj_fill(fb, (EpdRect){ cx[k] - 1, cy[k] - 1, sq, sq }, AJ_INK);
        const int hs = sq / 2;
        aj_fill(fb, (EpdRect){ w / 2 - hs / 2, y0 - 1, hs, hs }, AJ_INK);
        aj_fill(fb, (EpdRect){ w / 2 - hs / 2, y1 - hs + 1, hs, hs }, AJ_INK);
        aj_fill(fb, (EpdRect){ x0 - 1, h / 2 - hs / 2, hs, hs }, AJ_INK);
        aj_fill(fb, (EpdRect){ x1 - hs + 1, h / 2 - hs / 2, hs, hs }, AJ_INK);
    }
}

void aj_rx_bg_pre(uint8_t* fb, int w, int h) {
    if (s_bg < 4 || w < 200 || h < 200) return;
    const int level = s_bg - 4;
    if (s_ring_stale) { aj_rx_bg_release(); s_ring_stale = false; }
    const bool footer = aj_rx_footer_on();
    const int t = border_thickness();
    const int tt = aj_rx_header_on() ? (t < 14 ? t : 14) : t;
    const int tb = footer ? (t < 10 ? t : 10) : t;
    if (s_ring_state == 1 && (s_ring.w != w || s_ring.h != h || s_ring.t != t || s_ring.tt != tt || s_ring.tb != tb)) aj_rx_bg_release();
    if (s_ring_state == 0) s_ring_state = border_build(w, h, t, tt, tb) ? 1 : 2;
    if (s_ring_state == 1) {
        const bool binary = aj_rx_refresh_binary();
        const int mid = h - tt - tb;
        blit_strip(fb, s_ring.top, 0, 0, w, tt, binary);
        blit_strip(fb, s_ring.bottom, 0, h - tb, w, tb, binary);
        if (mid > 0) {
            blit_strip(fb, s_ring.left, 0, tt, t, mid, binary);
            blit_strip(fb, s_ring.right, w - t, tt, t, mid, binary);
        }
        return;
    }
    draw_block_frame(fb, w, h, level, footer);
}

void aj_rx_bg_post(uint8_t* fb, int w, int h) {
    if (s_bg < 1 || s_bg > 3 || w < 200 || h < 200) return;
    static const int k_step[3] = { 96, 64, 40 }, k_arm[3] = { 3, 4, 5 };
    const int level = s_bg - 1, step = k_step[level], arm = k_arm[level], lw = level == 0 ? 1 : 2;
    const int pad = arm + 3;  // 十字周围这一圈都要是白底 / this ring around the cross must all be white
    for (int yc = step / 2; yc < h - pad; yc += step) {
        for (int xc = step / 2; xc < w - pad; xc += step) {
            bool clear = true;
            for (int y = yc - pad; clear && y <= yc + pad; y += 2)
                for (int x = xc - pad; x <= xc + pad; x += 2)
                    if (fb_nib(fb, x, y) != 15) { clear = false; break; }
            if (!clear) continue;
            aj_fill(fb, (EpdRect){ xc - arm, yc, arm * 2 + 1, lw }, AJ_INK);
            aj_fill(fb, (EpdRect){ xc, yc - arm, lw, arm * 2 + 1 }, AJ_INK);
        }
    }
}

/* ---- 小部件 / Small pieces ---- */

void aj_rx_draw_ribbon(uint8_t* fb) { ribbon(fb, AJ_W - 34, 0, 22, 48, AJ_INK); }

void aj_rx_blit_image(uint8_t* fb, EpdRect box, const uint8_t* px, int w, int h) {
    if (!fb || !px || w <= 0 || h <= 0 || box.width <= 0 || box.height <= 0) return;
    int dw = w, dh = h;
    if (dw > box.width) { dh = (int)((int64_t)dh * box.width / dw); dw = box.width; }
    if (dh > box.height) { dw = (int)((int64_t)dw * box.height / dh); dh = box.height; }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    const int x0 = box.x + (box.width - dw) / 2, y0 = box.y + (box.height - dh) / 2;
    display_note_image_page((int)((int64_t)dw * dh * 1000 / ((int64_t)UI_LOCK_WIDTH * UI_LOCK_HEIGHT)));  // 含插图的页：更早清残影 / image page: clean ghosts sooner
    for (int y = 0; y < dh; ++y) {
        const uint8_t* row = px + (size_t)((int64_t)y * h / dh) * w;
        for (int x = 0; x < dw; ++x) {
            int v = aj_img_map(row[(int64_t)x * w / dw]);
            int t = aj_img_threshold(x0 + x, y0 + y);
            int level = (v * 3840 + t * 255) / 65280;
            if (level >= 15) continue;  // 底已是白 / The background is already white
            epd_draw_pixel(x0 + x, y0 + y, (uint8_t)(level * 17), fb);
        }
    }
}

EpdRect aj_rx_toast_rect(void) { return (EpdRect){ AJ_MARGIN, 560, AJ_W - 2 * AJ_MARGIN, 84 }; }

void aj_rx_draw_toast(uint8_t* fb, const char* msg) {
    if (!msg || !msg[0]) return;
    EpdRect r = aj_rx_toast_rect();
    aj_fill(fb, r, AJ_WHITE);
    aj_card_dark(fb, r);
    const int sh = shade();
    text_center_fit(fb, r.x + 24, r.width - sh - 48, r.y + (r.height - sh - AJ_PX_SMALL) / 2 - 4, AJ_PX_SMALL, msg, true, 15, 0);
}

/* ---- 帧缓冲读取 / Framebuffer access ---- */

#ifdef AJIE_HOST_PREVIEW
// 主机预览：竖屏 8 位一像素。/ Host preview: portrait, one byte per pixel.
static inline uint8_t gray_at(const uint8_t* fb, int x, int y) { return fb[y * AJ_W + x] >> 4; }
static void mark_ink_rows(const uint8_t* fb, EpdRect body, uint8_t* rows) {
    for (int y = body.y; y < body.y + body.height; ++y)
        for (int x = body.x; x < body.x + body.width; ++x)
            if (gray_at(fb, x, y) <= 7) { rows[y >> 3] |= (uint8_t)(1u << (y & 7)); break; }
}
#else
// 真机：4 位打包、按面板原始方向存放；换算与 epdiy 的 _rotate 一致。
// Device: 4-bit packed in raw panel orientation; mapping matches epdiy's _rotate.
static inline uint8_t gray_at(const uint8_t* fb, int x, int y) {
    const int W = epd_width(), H = epd_height();
    int rx = x, ry = y;
    switch (epd_get_rotation()) {
        case EPD_ROT_PORTRAIT: rx = W - 1 - y; ry = x; break;
        case EPD_ROT_INVERTED_LANDSCAPE: rx = W - 1 - x; ry = H - 1 - y; break;
        case EPD_ROT_INVERTED_PORTRAIT: rx = y; ry = H - 1 - x; break;
        default: break;
    }
    if (rx < 0 || rx >= W || ry < 0 || ry >= H) return 15;
    uint8_t b = fb[ry * W / 2 + rx / 2];
    return rx & 1 ? b >> 4 : b & 0x0F;
}
// 按原始内存顺序扫一遍，只在深色像素上换算坐标，比逐行跨步读快得多。
// Scan in raw memory order and map only dark pixels; far faster than strided portrait reads.
static void mark_ink_rows(const uint8_t* fb, EpdRect body, uint8_t* rows) {
    const int W = epd_width(), H = epd_height();
    const enum EpdRotation rot = epd_get_rotation();
    for (int ry = 0; ry < H; ++ry) {
        const uint8_t* row = fb + (size_t)ry * W / 2;
        for (int bx = 0; bx < W / 2; ++bx) {
            const uint8_t b = row[bx];
            if (b == 0xFF) continue;
            for (int k = 0; k < 2; ++k) {
                if (((k ? b >> 4 : b) & 0x0F) > 7) continue;
                const int rx = bx * 2 + k;
                int x = rx, y = ry;
                switch (rot) {
                    case EPD_ROT_PORTRAIT: x = ry; y = W - 1 - rx; break;
                    case EPD_ROT_INVERTED_LANDSCAPE: x = W - 1 - rx; y = H - 1 - ry; break;
                    case EPD_ROT_INVERTED_PORTRAIT: x = H - 1 - ry; y = rx; break;
                    default: break;
                }
                if (x >= body.x && x < body.x + body.width && y >= body.y && y < body.y + body.height)
                    rows[y >> 3] |= (uint8_t)(1u << (y & 7));
            }
        }
    }
}
#endif

void aj_rx_invert(uint8_t* fb, EpdRect r) {
    if (r.x < 0) { r.width += r.x; r.x = 0; }
    if (r.y < 0) { r.height += r.y; r.y = 0; }
    if (r.x + r.width > AJ_W) r.width = AJ_W - r.x;
    if (r.y + r.height > AJ_H) r.height = AJ_H - r.y;
    for (int y = r.y; y < r.y + r.height; ++y)
        for (int x = r.x; x < r.x + r.width; ++x) epd_draw_pixel(x, y, (uint8_t)((15 - gray_at(fb, x, y)) * 17), fb);
}

void aj_rx_draw_guides(uint8_t* fb, EpdRect body, int px, aj_rx_guide_t style) {
    if (style == AJ_RX_GUIDE_OFF || style >= AJ_RX_GUIDE_COUNT || px <= 0) return;
    uint8_t rows[AJ_H / 8 + 1];  // 每行一位，152 字节 / One bit per row, 152 bytes
    memset(rows, 0, sizeof(rows));
    mark_ink_rows(fb, body, rows);
    const int bottom = body.y + body.height;
#define INK(yy) ((rows[(yy) >> 3] >> ((yy) & 7)) & 1)
    // 先收集再画，免得扫到自己画的线。/ Collect first, then draw, so our own lines are not scanned.
    int lines[64], n = 0;
    int y = body.y;
    while (y < bottom && n < 64) {
        while (y < bottom && !INK(y)) ++y;
        if (y >= bottom) break;
        const int start = y;
        while (y < bottom && INK(y)) ++y;
        const int h = y - start;
        // 正文行高约等于字号；太高是图片，太矮是零星标点。/ Text rows are about px tall; taller is an image, shorter is stray punctuation.
        if (h >= px / 3 && h <= px * 2) {
            int next = y;
            while (next < bottom && !INK(next)) ++next;
            int gy = y + (px / 6 > 4 ? px / 6 : 4);
            if (next < bottom && gy > next - 3) gy = y + (next - y) / 2;
            if (gy + 3 < bottom) lines[n++] = gy;
        }
    }
#undef INK
    for (int i = 0; i < n; ++i) guide_line(fb, body.x, body.x + body.width, lines[i], style);
}

/* ---- 截图 / Screenshot ---- */

static void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t* p, uint32_t v) { put16(p, (uint16_t)v); put16(p + 2, (uint16_t)(v >> 16)); }

// 当前秒（时间未对时返回 false）。/ Current local time with seconds (false when the clock is unset).
static bool now_parts(int* y, int* mo, int* d, int* h, int* mi, int* s) {
    int wd;
    if (!aj_local_time(y, mo, d, &wd, h, mi)) return false;
    const pmu_snapshot_t* p = read_pico_pmu_get();
    static uint32_t base_unix;
    static int64_t base_us;
    const int64_t now = esp_timer_get_time();
    if (p->unix_sec != base_unix) { base_unix = p->unix_sec; base_us = now; }
    *s = (int)(((int64_t)base_unix + (now - base_us) / 1000000) % 60);
    return true;
}

esp_err_t aj_rx_screenshot(const uint8_t* fb, char* out_name, size_t n) {
    if (!fb) return ESP_ERR_INVALID_ARG;
    mkdir(AJ_RX_SHOT_DIR, 0775);
    char path[128], stem[48];
    int y, mo, d, h, mi, s;
    if (now_parts(&y, &mo, &d, &h, &mi, &s)) snprintf(stem, sizeof(stem), "ajie-%04d%02d%02d-%02d%02d%02d", y, mo, d, h, mi, s);
    else snprintf(stem, sizeof(stem), "ajie-nodate-%06lld", (long long)(esp_timer_get_time() / 1000000) % 1000000);
    struct stat st;
    snprintf(path, sizeof(path), AJ_RX_SHOT_DIR "/%s.bmp", stem);
    for (int k = 2; k < 10 && stat(path, &st) == 0; ++k) snprintf(path, sizeof(path), AJ_RX_SHOT_DIR "/%s-%d.bmp", stem, k);
    FILE* f = fopen(path, "wb");
    if (!f) return ESP_ERR_NOT_FOUND;
    // 4 位 16 级灰度 BMP：每行 684 像素 = 342 字节，补齐到 344。/ 4-bit 16-gray BMP: 684 px = 342 bytes, padded to 344.
    const int stride = ((AJ_W * 4 + 31) / 32) * 4;
    const uint32_t data = (uint32_t)stride * AJ_H, off = 14 + 40 + 16 * 4;
    uint8_t head[14 + 40 + 64];
    memset(head, 0, sizeof(head));
    head[0] = 'B'; head[1] = 'M';
    put32(head + 2, off + data);
    put32(head + 10, off);
    put32(head + 14, 40);
    put32(head + 18, AJ_W);
    put32(head + 22, AJ_H);  // 正数：自下而上 / Positive: bottom-up
    put16(head + 26, 1);
    put16(head + 28, 4);
    put32(head + 34, data);
    put32(head + 38, 2835);
    put32(head + 42, 2835);
    put32(head + 46, 16);
    for (int i = 0; i < 16; ++i) {
        uint8_t* e = head + 54 + i * 4;
        e[0] = e[1] = e[2] = (uint8_t)(i * 17);
    }
    bool ok = fwrite(head, 1, sizeof(head), f) == sizeof(head);
    // 一次攒 8 行再写，减少 FAT 小块写入。/ Batch 8 rows per write to avoid tiny FAT writes.
    enum { BATCH = 8 };
    uint8_t* buf = heap_caps_malloc((size_t)stride * BATCH, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) ok = false;
    for (int row = AJ_H - 1; ok && row >= 0; row -= BATCH) {
        int lines = row + 1 < BATCH ? row + 1 : BATCH;
        for (int k = 0; k < lines; ++k) {
            uint8_t* o = buf + (size_t)k * stride;
            memset(o, 0, (size_t)stride);
            const int yy = row - k;
            for (int x = 0; x < AJ_W; x += 2)
                o[x / 2] = (uint8_t)(gray_at(fb, x, yy) << 4 | gray_at(fb, x + 1, yy));
        }
        ok = fwrite(buf, (size_t)stride, (size_t)lines, f) == (size_t)lines;
    }
    free(buf);
    ok = (fclose(f) == 0) && ok;
    if (!ok) {
        remove(path);
        ESP_LOGW(TAG, "screenshot write failed");
        return ESP_FAIL;
    }
    const char* name = strrchr(path, '/');
    if (out_name && n) snprintf(out_name, n, "%s", name ? name + 1 : path);
    ESP_LOGI(TAG, "screenshot %s", path);
    return ESP_OK;
}
