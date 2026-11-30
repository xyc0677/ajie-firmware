/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 屏保（锁屏画面）：适度。每张 6~10 个元素——一条页眉、一两个大字、细线分隔、几处对齐的方块点缀，
 * 纯黑白；没有堆叠卡片、投影、斜纹、撕口和多层小标签。
 * 书籍封面 / 日期诗文 / 我的图片 / 经典 / 阅读足迹 / 保留当前页 / 老黄历 / 日历页 / 方块 / 图片锁屏 / 阅读小票。
 * 锁屏时整屏画一次，之后屏幕保持不耗电，所以画面上不放时刻（会过时），只放日期。取不到图或未对时退回日期诗文。
 *
 * AJie screensaver (lock face): moderate. Six to ten elements per face - one masthead, one or two big figures, hairline
 * rules and a few aligned block accents; pure black and white; no stacked cards, shadows, hatching, tear-offs or
 * layered captions. Painted once at lock; the panel then holds it, so no time of day is shown (it would go stale),
 * only the date.
 */
#include "ajie_screensaver.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ajie_almanac_face.h"
#include "ajie_library.h"
#include "ajie_overlay.h"
#include "ajie_life.h"
#include "ajie_lunar.h"
#include "ajie_prefs.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "book_epub.h"
#include "book_source.h"
#include "book_image.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "read_pico_sd.h"
#include "ui_kit.h"

static const char* TAG = "ajie_saver";

#ifndef AJ_SAVER_PHOTO_DIR
#define AJ_SAVER_PHOTO_DIR "/sdcard/screensaver"
#endif
#define IMG_MAX (2u * 1024u * 1024u)

#define M AJ_MARGIN

static void* psram(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

static bool today(int* y, int* mo, int* d, int* wd) {
    int h, mi;
    return aj_local_time(y, mo, d, wd, &h, &mi);
}

// 一行居中文字：太宽就逐步缩小字号（不低于 min_px）。返回实际字号。
// One centered line; shrinks the size step by step when too wide (not below min_px). Returns the size used.
static int line_center(uint8_t* fb, int y, int px, int min_px, const char* s, bool bold, int maxw) {
    while (px > min_px && aj_text_w(px, s, bold) > maxw) px -= 2;
    if (aj_text_w(px, s, bold) > maxw) {
        aj_text_fit_t(fb, (AJ_W - maxw) / 2, y, maxw, px, s, bold, AJ_T_INK, 15);
        return px;
    }
    aj_text_center_t(fb, AJ_W / 2, y, px, s, bold, AJ_T_INK, 15);
    return px;
}

// 页眉：左端一个实心方块 + 左文字 + 右文字，下面一条黑线。/ Masthead: a solid square, left text, right text and a rule below.
static void mast(uint8_t* fb, const char* left, const char* right) {
    aj_fill(fb, (EpdRect){ M, 62, 22, 22 }, AJ_INK);
    const int rw = (right && right[0]) ? aj_text_w(26, right, false) + 24 : 0;
    const int lpx = aj_fit_px(left, 30, 20, AJ_W - 2 * M - 38 - rw, true);  // 设备名称较长时缩小 / shrink a long device name
    aj_text_t(fb, M + 38, 54 + (30 - lpx) / 2, lpx, left, true, AJ_T_INK, 15);
    if (right && right[0]) aj_text_right_t(fb, AJ_W - M, 58, 26, right, false, AJ_T_INK, 15);
    aj_fill(fb, (EpdRect){ M, 106, AJ_W - 2 * M, 3 }, AJ_INK);
}

// 页脚：一条细线，左边三个方块，右边一行小字。/ Footer: a hairline, three squares at the left and a small line at the right.
static void foot(uint8_t* fb, const char* text) {
    aj_fill(fb, (EpdRect){ M, AJ_H - 104, AJ_W - 2 * M, 2 }, AJ_INK);
    for (int i = 0; i < 3; i++) aj_fill(fb, (EpdRect){ M + i * 26, AJ_H - 76, 14, 14 }, AJ_INK);
    if (text && text[0]) {
        const int fpx = aj_fit_px(text, 26, 18, AJ_W - 2 * M - 120, false);
        aj_text_right_t(fb, AJ_W - M, AJ_H - 82 + (26 - fpx) / 2, fpx, text, false, AJ_T_INK, 15);
    }
}

// 一列文字：以 cx 为中心，太宽就缩小。/ One column of text centered on cx, shrinking when too wide.
static void col_text(uint8_t* fb, int cx, int y, int maxw, int px, const char* s, bool bold) {
    while (px > 22 && aj_text_w(px, s, bold) > maxw) px -= 2;
    aj_text_center_t(fb, cx, y, px, s, bold, AJ_T_INK, 15);
}

// 一天的日期文字。/ A date string.
static void date_str(char* out, size_t n) {
    int y, mo, d, wd;
    if (today(&y, &mo, &d, &wd)) snprintf(out, n, "%d月%d日  周%s", mo, d, aj_wday_names[wd]);
    else snprintf(out, n, "%s", ajie_prefs_device_name());
}

/* ---- 图片 / Pictures ---- */

// 灰度图居中裁剪铺满 r（可放大）。/ Center-crop a gray image to fill r (upscaling allowed).
static void blit_fill(uint8_t* fb, EpdRect r, const uint8_t* src, int sw, int sh) {
    uint8_t* row = psram((size_t)r.width);
    if (!row) return;
    int cx = 0, cy = 0, cw = sw, ch = sh;
    if ((int64_t)sw * r.height > (int64_t)sh * r.width) { cw = (int)((int64_t)sh * r.width / r.height); cx = (sw - cw) / 2; }
    else { ch = (int)((int64_t)sw * r.height / r.width); cy = (sh - ch) / 2; }
    for (int y = 0; y < r.height; y++) {
        int sy = cy + (int)((int64_t)y * ch / r.height);
        for (int x = 0; x < r.width; x++) row[x] = src[sy * sw + cx + (int)((int64_t)x * cw / r.width)];
        aj_blit_gray(fb, r.x, r.y + y, r.width, 1, row, r.width);
    }
    free(row);
}


// 图片和屏幕比例差太多时，居中裁剪会切掉太多（封面的书名、两侧文字被切掉），改成完整显示（白边）。
// When the picture's shape differs a lot from the screen, a center-crop cuts too much (a cover's title and side text get chopped), so show it whole with white margins.
static bool photo_crop_ok(int w, int h) {
    if (w <= 0 || h <= 0) return true;
    const double sa = (double)AJ_W / (double)AJ_H, ia = (double)w / (double)h;
    const double kept = ia > sa ? sa / ia : ia / sa;  // 裁剪后保留的比例 / fraction kept after cropping
    return (1.0 - kept) <= 0.12;
}

// 没有封面图时的封面：整块黑，书名白字居中。/ Cover without an image: solid black with the title in white.
static void plain_cover(uint8_t* fb, EpdRect r, const char* title) {
    aj_fill(fb, r, AJ_INK);
    int px = 48;
    aj_text_wrap_t(fb, r.x + 36, r.y + r.height / 3, r.width - 72, px, px + 14, title, 4, true, 15, 0);
}

// 封面画进 r：有图铺满，没有就是黑底白字。返回是否是真实封面图。
// Paint the cover into r: image when there is one, else plain black. Returns whether it is a real image.
static void draw_cover_img(uint8_t* fb, const aj_book_t* b, EpdRect r) {
    bool drawn = false;
    if (b->epub) {
        uint8_t* data = NULL;
        size_t len = 0;
        if (book_any_info(b->path, NULL, 0, NULL, 0, &data, &len, IMG_MAX) == ESP_OK && data) {
            uint8_t* px = NULL;
            uint16_t w = 0, h = 0;
            if (book_image_decode(data, len, 648u * 1000u, &px, &w, &h) && px) {
                blit_fill(fb, r, px, w, h);
                drawn = true;
                free(px);
            }
            free(data);
        }
    }
    if (!drawn) plain_cover(fb, r, b->title);
    aj_round_stroke(fb, r, 0, 2, AJ_INK);
}

/* ---- 日期诗文 / Date and poem ---- */

// 页眉（日期 + 农历）、诗句大字配一道竖线、署名、页脚。/ Masthead (date + lunar), the verse in big type beside a rule, the byline, a footer.
static void draw_poem(uint8_t* fb) {
    ui_clear_page(fb);
    int y, mo, d, wd;
    char t[96], u[48] = "";
    const bool have = today(&y, &mo, &d, &wd);
    if (have) {
        snprintf(t, sizeof(t), "%d月%d日  周%s", mo, d, aj_wday_names[wd]);
        aj_lunar_t l;
        if (ajie_lunar_from_solar(y, mo, d, &l)) snprintf(u, sizeof(u), "%s", l.date_str);
        mast(fb, t, u);
    } else {
        mast(fb, ajie_prefs_device_name(), "");
    }
    char poem[512];
    const int i = aj_poem_today();
    if (i >= 0 && aj_poem_line(i, poem, sizeof(poem))) {
        char* f[12];
        int nf = 0;
        char* sv = NULL;
        for (char* tk = strtok_r(poem, "|", &sv); tk && nf < 12; tk = strtok_r(NULL, "|", &sv)) f[nf++] = tk;
        const int top = 430, x = M + 44;
        aj_text_t(fb, M, 250, 170, "“", true, AJ_T_INK, 15);
        int ty = top;
        for (int k = 2; k < nf && ty < AJ_H - 330; k++)
            ty = aj_text_wrap_t(fb, x, ty, AJ_W - x - M, 54, 86, f[k], 3, true, AJ_T_INK, 15);
        aj_fill(fb, (EpdRect){ M, top, 8, ty - top }, AJ_INK);
        if (nf >= 2) {
            snprintf(t, sizeof(t), "%s《%s》", f[1], f[0]);
            aj_text_right_t(fb, AJ_W - M, ty + 36, 30, t, false, AJ_T_INK, 15);
        }
    } else {
        const char* nm = ajie_prefs_device_name();
        const int hp = aj_fit_px(nm, AJ_PX_HERO, 60, AJ_W - 2 * M, true);
        aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 - 80 + (AJ_PX_HERO - hp) / 2, hp, nm, true, AJ_T_INK, 15);
    }
    foot(fb, ajie_prefs_device_name());
}

/* ---- 书籍封面 / Book cover ---- */

// 带粗边的封面 + 左上角“继续阅读”角标，下面书名、作者、进度条和百分比，页脚是日期。
// A thick-framed cover with a "continue reading" corner tile; title, author, progress bar and percent below; the date in the footer.
static bool draw_cover(uint8_t* fb) {
    const aj_book_t* b = ajie_library_last();
    if (!b) return false;
    ui_clear_page(fb);
    const EpdRect r = { (AJ_W - 440) / 2, 138, 440, 620 };
    draw_cover_img(fb, b, r);
    aj_round_stroke(fb, (EpdRect){ r.x - 12, r.y - 12, r.width + 24, r.height + 24 }, 0, 4, AJ_INK);
    const EpdRect tag = { r.x - 12, r.y - 12 - 50, 190, 50 };  // 压在边框上沿的页签 / a tab sitting on the top edge of the frame
    aj_fill(fb, tag, AJ_INK);
    aj_text_center_t(fb, tag.x + tag.width / 2, tag.y + 9, 28, "继续阅读", true, 15, 0);
    const int ty = r.y + r.height + 58;
    const int px = line_center(fb, ty, 46, 30, b->title, true, AJ_W - 2 * M);
    int by = ty + px + 22;
    if (b->author[0]) {
        line_center(fb, by, 30, 22, b->author, false, AJ_W - 2 * M);
        by += 56;
    }
    if (b->has_progress) {
        const int bw = 350, bx = r.x;
        aj_round_stroke(fb, (EpdRect){ bx, by, bw, 20 }, 0, 3, AJ_INK);
        aj_fill(fb, (EpdRect){ bx, by, bw * b->pct / 100, 20 }, AJ_INK);
        char t[16];
        snprintf(t, sizeof(t), "%d%%", b->pct);
        aj_text_t(fb, bx + bw + 20, by - 8, 36, t, true, AJ_T_INK, 15);
    }
    char d[48];
    date_str(d, sizeof(d));
    foot(fb, d);
    return true;
}

/* ---- 阅读小票 / Reading ticket ---- */

// 分钟写成“3 小时 20 分”“45 分”“—”。/ Minutes as "3 小时 20 分", "45 分" or "—".
static void ticket_dur(char* out, size_t n, int min) {
    if (min < 0) snprintf(out, n, "—");
    else if (min >= 60) snprintf(out, n, "%d 小时 %d 分", min / 60, min % 60);
    else snprintf(out, n, "%d 分", min);
}

// 页眉、封面、书名作者、进度条，再并排两栏：累计阅读和预计读完，页脚日期。
// Masthead, cover, title and author, a progress bar, then two side-by-side columns (read so far, time left), the date in the footer.
static bool draw_ticket(uint8_t* fb) {
    const aj_book_t* b = ajie_library_last();
    if (!b) return false;
    ui_clear_page(fb);
    char d[48];
    date_str(d, sizeof(d));
    mast(fb, "休眠中", d);
    const EpdRect r = { (AJ_W - 360) / 2, 144, 360, 500 };
    draw_cover_img(fb, b, r);
    aj_round_stroke(fb, (EpdRect){ r.x - 10, r.y - 10, r.width + 20, r.height + 20 }, 0, 4, AJ_INK);
    const int ty = r.y + r.height + 48;
    const int px = line_center(fb, ty, 42, 28, b->title, true, AJ_W - 2 * M);
    int by = ty + px + 18;
    if (b->author[0]) {
        line_center(fb, by, 28, 22, b->author, false, AJ_W - 2 * M);
        by += 52;
    }
    ajie_stats_books_load();
    const aj_book_stat_t* bs = ajie_stats_book_find(ajie_stats_path_hash(b->path));
    const int pct = b->has_progress ? b->pct : bs ? bs->last_pct : 0;
    const int bw = AJ_W - 2 * M - 110, bx = M;
    aj_round_stroke(fb, (EpdRect){ bx, by, bw, 20 }, 0, 3, AJ_INK);
    aj_fill(fb, (EpdRect){ bx, by, bw * pct / 100, 20 }, AJ_INK);
    char t[24];
    snprintf(t, sizeof(t), "%d%%", pct);
    aj_text_right_t(fb, AJ_W - M, by - 10, 38, t, true, AJ_T_INK, 15);
    // 两栏：累计阅读 | 预计读完。/ Two columns: read so far | time left.
    const int cy = by + 70, colw = (AJ_W - 2 * M) / 2;
    aj_fill(fb, (EpdRect){ M, cy - 14, AJ_W - 2 * M, 2 }, AJ_INK);
    aj_fill(fb, (EpdRect){ AJ_W / 2 - 1, cy, 2, 112 }, AJ_INK);
    const int total_min = bs ? (int)(bs->total_sec / 60) : -1;
    int left_min = -1;
    if (total_min > 0 && pct > 0) {
        long rem = (long)total_min * (100 - pct) / pct;
        left_min = rem > 99999 ? 99999 : (int)rem;
    }
    char v[40];
    ticket_dur(v, sizeof(v), total_min);
    col_text(fb, M + colw / 2, cy + 8, colw - 24, 40, v, true);
    col_text(fb, M + colw / 2, cy + 68, colw - 24, 26, "累计阅读", false);
    ticket_dur(v, sizeof(v), left_min);
    col_text(fb, AJ_W / 2 + colw / 2, cy + 8, colw - 24, 40, v, true);
    col_text(fb, AJ_W / 2 + colw / 2, cy + 68, colw - 24, 26, "预计读完", false);
    foot(fb, "");
    return true;
}

/* ---- 我的图片 / My pictures ---- */

static bool is_image(const char* name) {
    const char* ext = strrchr(name, '.');
    return ext && (!strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg") || !strcasecmp(ext, ".png"));
}

// 照片铺满整屏；日期签只在“图片锁屏样式”选了叠加时才画。/ The photo fills the screen; the date tile only appears when an overlay style is picked.
static bool draw_photo(uint8_t* fb) {
    read_pico_sd_info_t info = {0};
    if (read_pico_sd_get_info(&info) != ESP_OK || !info.mounted) return false;
    // AJie 主题：图片包是 screensaver 下的子文件夹。/ AJie theme: a pack is a subfolder of screensaver.
    char sdir[96];
    ajie_prefs_saver_dir(sdir, sizeof(sdir));
    DIR* dir = opendir(sdir);
    if (!dir) return false;
    int count = 0;
    struct dirent* e;
    while ((e = readdir(dir))) if (e->d_name[0] != '.' && is_image(e->d_name)) count++;
    if (!count) { closedir(dir); return false; }
    int pick = (int)(esp_random() % (uint32_t)count);
    rewinddir(dir);
    char path[560] = "";  // 目录最长 ~300 + 文件名最长 255 / folder up to ~300 plus a name up to 255
    while ((e = readdir(dir))) {
        if (e->d_name[0] == '.' || !is_image(e->d_name)) continue;
        if (pick-- == 0) { snprintf(path, sizeof(path), "%s/%s", sdir, e->d_name); break; }
    }
    closedir(dir);
    struct stat st;
    if (!path[0] || stat(path, &st) != 0 || st.st_size <= 0 || (size_t)st.st_size > IMG_MAX) return false;
    uint8_t* data = psram((size_t)st.st_size);
    FILE* f = data ? fopen(path, "rb") : NULL;
    bool ok = f && fread(data, (size_t)st.st_size, 1, f) == 1;
    if (f) fclose(f);
    uint8_t* px = NULL;
    uint16_t w = 0, h = 0;
    if (ok) ok = book_image_decode(data, (size_t)st.st_size, 648u * 1000u, &px, &w, &h) && px;
    free(data);
    if (!ok) { ESP_LOGW(TAG, "decode failed: %s", path); return false; }
    ui_clear_page(fb);
    if (photo_crop_ok(w, h)) blit_fill(fb, (EpdRect){ 0, 0, AJ_W, AJ_H }, px, w, h);
    else aj_photo_blit(fb, (EpdRect){ 0, 0, AJ_W, AJ_H }, px, w, h, false);
    free(px);
    // 日期签跟“图片锁屏样式”走：铺满屏幕（默认）整屏只有图片，不画任何字；选了叠加日期才画。
    // The date tile follows the picture-lock style: Fill (the default) shows the picture alone; the tile is drawn only when an overlay style is picked.
    if (ajie_prefs_frame_style() != 0) {   // 左下角一小块白底日期签。/ A small white date tile at the bottom left.
        char d[48];
        date_str(d, sizeof(d));
        const int tw = aj_text_w(28, d, true) + 40;
        const EpdRect tile = { 28, AJ_H - 28 - 62, tw, 62 };
        aj_fill(fb, tile, AJ_WHITE);
        aj_round_stroke(fb, tile, 0, 3, AJ_INK);
        aj_text_t(fb, tile.x + 20, tile.y + 15, 28, d, true, AJ_T_INK, 15);
    }
    ESP_LOGI(TAG, "photo %s", path);
    return true;
}

/* ---- 阅读足迹 / Reading footprint ---- */

// 页眉、累计小时大数字、近 7 天柱状图、底部三栏（今日 / 连续 / 读完）。
// Masthead, the total hours as a huge figure, a 7-day bar chart and three bottom columns (today / streak / finished).
static void draw_stats(uint8_t* fb) {
    ui_clear_page(fb);
    aj_stats_t st;
    ajie_stats_get(&st);
    char d[48], v[24], t[48];
    date_str(d, sizeof(d));
    mast(fb, "阅读足迹", d);
    snprintf(v, sizeof(v), "%u", (unsigned)(st.total_min / 60));
    aj_text_center_t(fb, AJ_W / 2, 150, 250, v, true, AJ_T_INK, 15);
    aj_text_center_t(fb, AJ_W / 2, 450, 40, "小时 · 累计阅读", true, AJ_T_INK, 15);
    // 近 7 天：框里按比例填黑，今天整块实心。/ Last 7 days: outlined bars filled in proportion, today solid.
    int mins[7], mx = 30;
    for (int i = 0; i < 7; i++) {
        mins[i] = st.dated ? ajie_stats_day(6 - i) : 0;
        if (mins[i] < 0) mins[i] = 0;
        if (mins[i] > mx) mx = mins[i];
    }
    const int bw = 56, gap = 24, x0 = (AJ_W - (7 * bw + 6 * gap)) / 2, base = 790, maxh = 210;
    aj_text_t(fb, M, 520, 26, "近 7 天", false, AJ_T_INK, 15);
    for (int i = 0; i < 7; i++) {
        const int h = 8 + (maxh - 8) * mins[i] / mx;
        const EpdRect br = { x0 + i * (bw + gap), base - h, bw, h };
        if (i == 6) aj_fill(fb, br, AJ_INK);
        else aj_round_stroke(fb, br, 0, 3, AJ_INK);
    }
    aj_fill(fb, (EpdRect){ M, base + 6, AJ_W - 2 * M, 3 }, AJ_INK);
    // 三栏。/ Three columns.
    const int cw = (AJ_W - 2 * M) / 3, cy = 880;
    aj_fill(fb, (EpdRect){ M, cy - 18, AJ_W - 2 * M, 2 }, AJ_INK);
    const int vals[3] = { st.dated ? st.today_min : 0, st.dated ? st.streak : 0, st.finished };
    static const char* const names[3] = { "今日分钟", "连续天数", "读完本数" };
    for (int i = 0; i < 3; i++) {
        snprintf(t, sizeof(t), "%d", vals[i]);
        aj_text_center_t(fb, M + i * cw + cw / 2, cy + 6, 84, t, true, AJ_T_INK, 15);
        aj_text_center_t(fb, M + i * cw + cw / 2, cy + 120, 28, names[i], false, AJ_T_INK, 15);
        if (i) aj_fill(fb, (EpdRect){ M + i * cw - 1, cy, 2, 160 }, AJ_INK);
    }
    foot(fb, "");
}

/* ---- 保留当前页 / Keep current page ---- */

// 透明图片：背景选“休眠前那一页”时保留当前页，只对图片覆盖的那一块局刷；文件夹里没有图片时也退回保留当前页（月亮徽标）。
// Transparent picture: with the "page before sleep" background the page is kept and only the picture's rectangle is pushed; with no
// picture in the folder it falls back to keeping the page too (moon badge).
bool ajie_screensaver_keeps_page(void) {
    const aj_saver_t s = ajie_prefs_saver();
    return s == AJ_SAVER_RESUME || (s == AJ_SAVER_OVERLAY && (ajie_prefs_overlay_bg() == 0 || ajie_overlay_count() == 0));
}

// 保留当前页时只在右上角压一小块白底月亮，没有文字、投影。/ Over the kept page: one small white tile with a moon, no text or shadow.
EpdRect ajie_screensaver_draw_badge(uint8_t* fb) {
    if (ajie_prefs_saver() == AJ_SAVER_OVERLAY) {
        EpdRect r;
        if (ajie_overlay_draw(fb, &r)) return r;  // 叠上透明图，返回它覆盖的那一块 / blended; return the rectangle it covers
    }
    const int s = 72;
    const EpdRect area = { AJ_W - 20 - s, 14, s, s };
    aj_fill(fb, area, AJ_WHITE);
    aj_icon(fb, area.x + 16, area.y + 16, AJ_ICON_SLEEP, 40, AJ_INK, AJ_WHITE);
    return area;
}

/* ---- 老黄历 / Almanac ---- */

// 宜 / 忌 各一块：左边方块里一个大字，右边最多两行事项。/ One block each for 宜 and 忌: a big character in a square, up to two lines of items.
static void yiji_block(uint8_t* fb, int y, const char* label, const char* const items[4], bool solid) {
    char t[200] = "";
    for (int i = 0; i < 4; i++) {
        if (!items[i] || !items[i][0]) continue;
        const size_t n = strlen(t);
        snprintf(t + n, sizeof(t) - n, "%s%s", n ? "  " : "", items[i]);
    }
    const EpdRect sq = { M, y, 92, 92 };
    if (solid) aj_fill(fb, sq, AJ_INK);
    else aj_round_stroke(fb, sq, 0, 4, AJ_INK);
    aj_text_center_t(fb, sq.x + sq.width / 2, sq.y + 14, 64, label, true, solid ? 15 : AJ_T_INK, solid ? 0 : 15);
    aj_text_wrap_t(fb, M + 120, y + 2, AJ_W - 2 * M - 120, 38, 54, t, 2, true, AJ_T_INK, 15);
}

// 页眉（年月 + 干支年）、大日期、星期与农历、一道粗线、宜、忌、页脚（日柱月柱）。
// Masthead (year-month + sexagenary year), the big date, weekday and lunar, a thick rule, 宜, 忌, a footer (day and month pillars).
static bool draw_almanac(uint8_t* fb) {
    int y, mo, d, wd;
    if (!today(&y, &mo, &d, &wd)) return false;
    aj_almanac_t a;
    if (!ajie_almanac_from_solar(y, mo, d, &a)) return false;
    ui_clear_page(fb);
    char t[64];
    snprintf(t, sizeof(t), "%d年%d月", y, mo);
    mast(fb, t, a.lunar.year_str);
    snprintf(t, sizeof(t), "%d", d);
    aj_text_center_t(fb, AJ_W / 2, 130, 290, t, true, AJ_T_INK, 15);
    snprintf(t, sizeof(t), "星期%s  ·  农历%s", aj_wday_names[wd], a.lunar.date_str);
    line_center(fb, 460, 42, 28, t, true, AJ_W - 2 * M);
    aj_fill(fb, (EpdRect){ M, 560, AJ_W - 2 * M, 6 }, AJ_INK);
    yiji_block(fb, 620, "宜", a.yi, true);
    yiji_block(fb, 780, "忌", a.ji, false);
    aj_fill(fb, (EpdRect){ M, 930, AJ_W - 2 * M, 2 }, AJ_INK);
    snprintf(t, sizeof(t), "冲%s  ·  煞%s", a.clash_str, a.sha ? a.sha : "");
    aj_text_center_t(fb, AJ_W / 2, 960, 34, t, true, AJ_T_INK, 15);
    snprintf(t, sizeof(t), "距%s还有 %d 天", ajie_lunar_term_name(a.term_next), a.days_to_next);
    aj_text_center_t(fb, AJ_W / 2, 1020, 30, t, false, AJ_T_INK, 15);
    snprintf(t, sizeof(t), "%s日  %s月", a.day_gz, a.month_gz);
    foot(fb, t);
    return true;
}

/* ---- 日历页 / Calendar page ---- */

static int month_len(int y, int m) {
    static const int k[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return k[(m - 1) % 12];
}

// 页眉、左边大日期、右边星期和农历、一道线、星期表头、整月月历（今天反白成方块）。
// Masthead, the big day at the left, weekday and lunar at the right, a rule, the weekday header and the month grid (today inverted).
static bool draw_calendar(uint8_t* fb) {
    int y, mo, d, wd;
    if (!today(&y, &mo, &d, &wd)) return false;
    ui_clear_page(fb);
    char t[48];
    aj_lunar_t l;
    const bool lunar = ajie_lunar_from_solar(y, mo, d, &l);
    snprintf(t, sizeof(t), "%d年%d月", y, mo);
    mast(fb, t, lunar ? l.year_str : "");
    snprintf(t, sizeof(t), "%d", d);
    aj_text_t(fb, M, 124, 300, t, true, AJ_T_INK, 15);
    const int rx = M + aj_text_w(300, t, true) + 36;
    snprintf(t, sizeof(t), "星期%s", aj_wday_names[wd]);
    aj_text_t(fb, rx, 200, 50, t, true, AJ_T_INK, 15);
    if (lunar) {
        snprintf(t, sizeof(t), "农历%s", l.date_str);
        aj_text_t(fb, rx, 276, 34, t, false, AJ_T_INK, 15);
        if (l.festival || l.term_name) {
            aj_fill(fb, (EpdRect){ rx, 336, 16, 16 }, AJ_INK);
            aj_text_t(fb, rx + 28, 326, 30, l.festival ? l.festival : l.term_name, true, AJ_T_INK, 15);
        }
    }
    aj_fill(fb, (EpdRect){ M, 470, AJ_W - 2 * M, 4 }, AJ_INK);
    const int cw = (AJ_W - 2 * M) / 7, x0 = M + (AJ_W - 2 * M - cw * 7) / 2;
    for (int c = 0; c < 7; c++) aj_text_center_t(fb, x0 + c * cw + cw / 2, 496, 28, aj_wday_names[c], true, AJ_T_INK, 15);
    aj_fill(fb, (EpdRect){ M, 540, AJ_W - 2 * M, 2 }, AJ_INK);
    // 当月 1 号是星期几：1970-01-01 是星期四。/ Weekday of the 1st: 1970-01-01 was a Thursday.
    const int first = (ajie_days_from_civil(y, mo, 1) % 7 + 4 + 7) % 7;
    const int rh = 88, ry = 556;
    for (int dd = 1; dd <= month_len(y, mo); dd++) {
        const int cell = first + dd - 1, c = cell % 7, r = cell / 7;
        const int cx = x0 + c * cw + cw / 2, cy = ry + r * rh;
        snprintf(t, sizeof(t), "%d", dd);
        if (dd == d) {
            aj_fill(fb, (EpdRect){ cx - 32, cy - 4, 64, 64 }, AJ_INK);
            aj_text_center_t(fb, cx, cy + 10, 34, t, true, 15, 0);
        } else {
            aj_text_center_t(fb, cx, cy + 10, 34, t, false, AJ_T_INK, 15);
        }
    }
    foot(fb, "");
    return true;
}

/* ---- 方块 / Blocks ---- */

// 页眉、三块大色块、大日期、星期与农历、页脚。版式按日子在三种里轮换，不随机，同一天看起来一样。
// Masthead, three big blocks, the date, weekday and lunar, a footer. The layout cycles among three by day; it is not
// random, so a day always looks the same.
static void draw_mosaic(uint8_t* fb) {
    ui_clear_page(fb);
    int y = 2026, mo = 1, d = 1, wd = 0;
    const bool have = today(&y, &mo, &d, &wd);
    char t[64];
    mast(fb, have ? "方块" : ajie_prefs_device_name(), "");
    const int layout = have ? d % 3 : 0;
    const int w = AJ_W - 2 * M, oy = 140, gap = 24;
    EpdRect a, b, c;
    if (layout == 0) {
        a = (EpdRect){ M, oy, w * 62 / 100, 480 };
        b = (EpdRect){ M + w * 62 / 100 + gap, oy, w - w * 62 / 100 - gap, 228 };
        c = (EpdRect){ M + w * 62 / 100 + gap, oy + 252, w - w * 62 / 100 - gap, 228 };
    } else if (layout == 1) {
        a = (EpdRect){ M, oy, w, 240 };
        b = (EpdRect){ M, oy + 264, w * 40 / 100, 216 };
        c = (EpdRect){ M + w * 40 / 100 + gap, oy + 264, w - w * 40 / 100 - gap, 216 };
    } else {
        a = (EpdRect){ M, oy, w * 38 / 100, 480 };
        b = (EpdRect){ M + w * 38 / 100 + gap, oy, w - w * 38 / 100 - gap, 300 };
        c = (EpdRect){ M + w * 38 / 100 + gap, oy + 324, w - w * 38 / 100 - gap, 156 };
    }
    aj_fill(fb, a, AJ_INK);
    aj_round_stroke(fb, b, 0, 4, AJ_INK);
    aj_fill(fb, c, AJ_INK);
    if (have) {
        snprintf(t, sizeof(t), "%02d.%02d", mo, d);
        aj_text_center_t(fb, AJ_W / 2, 690, 190, t, true, AJ_T_INK, 15);
        aj_lunar_t l;
        if (ajie_lunar_from_solar(y, mo, d, &l)) snprintf(t, sizeof(t), "星期%s  ·  农历%s", aj_wday_names[wd], l.date_str);
        else snprintf(t, sizeof(t), "星期%s", aj_wday_names[wd]);
        line_center(fb, 940, 42, 28, t, true, AJ_W - 2 * M);
    } else {
        const char* nm = ajie_prefs_device_name();
        const int hp = aj_fit_px(nm, AJ_PX_HERO, 60, AJ_W - 2 * M, true);
        aj_text_center_t(fb, AJ_W / 2, 700 + (AJ_PX_HERO - hp) / 2, hp, nm, true, AJ_T_INK, 15);
    }
    foot(fb, "");
}

// 图片类屏保找不到图片（比如换了 TF 卡、文件夹是空的）时，不再退回显示日期时间的诗文页，而是一张干净的白屏加月亮徽标。
// When a picture saver finds no usable picture (new TF card, empty folder) it no longer falls back to the date-and-poem page; it shows a clean white screen with the moon badge.
static void blank_with_badge(uint8_t* fb) {
    ui_clear_page(fb);
    (void)ajie_screensaver_draw_badge(fb);
}

void ajie_screensaver_draw(uint8_t* fb, const uint8_t* classic_image) {
    switch (ajie_prefs_saver()) {
        case AJ_SAVER_RESUME: ajie_screensaver_draw_badge(fb); return;
        case AJ_SAVER_ALMANAC: if (draw_almanac(fb)) return; break;
        case AJ_SAVER_CLASSIC: ui_draw_full_image(fb, classic_image); return;
        case AJ_SAVER_COVER: if (draw_cover(fb)) return; break;
        case AJ_SAVER_PHOTO: if (draw_photo(fb)) return; blank_with_badge(fb); return;
        case AJ_SAVER_STATS: draw_stats(fb); return;
        case AJ_SAVER_CALENDAR: if (draw_calendar(fb)) return; break;
        case AJ_SAVER_MOSAIC: draw_mosaic(fb); return;
        case AJ_SAVER_FRAME: if (ajie_frame_saver_draw(fb)) return; blank_with_badge(fb); return;
        case AJ_SAVER_TICKET: if (draw_ticket(fb)) return; break;
        case AJ_SAVER_OVERLAY:  // 纯白底：一张透明贴纸 / plain white: a transparent sticker
            ui_clear_page(fb);
            if (ajie_overlay_draw(fb, NULL)) return;
            blank_with_badge(fb);
            return;
        default: break;
    }
    draw_poem(fb);
}
