/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 乐谱：书籍引擎不支持 PDF，所以按图片曲谱做。TF 卡 scores 文件夹里，每首曲子是一个文件夹（JPG/PNG
 * 按文件名自然排序当作多页）或一个 CBZ（zip 里的图片，复用 zip_reader）。看谱时整页等比留白显示；点左三分之一
 * 上一页、右三分之一下一页、中间呼出信息条；左右滑也翻页。看谱时三个键归本页：左键上一页、右键下一页、
 * 中键清残影，长按中键回曲目表（主循环按 app_ajie_score_wants_keys() 让出按键，和阅读器的按键翻页同一个口子）。
 * 翻页交互参考 MobileSheets / forScore 的“点边缘翻页”和 KOReader 的漫画（CBZ）阅读（只参考交互，代码为自写）。
 *
 * AJie sheet music: the book engine has no PDF, so scores are images. In the TF scores folder each piece is
 * a folder (JPG/PNG in natural file-name order as pages) or a CBZ (images in a zip, via zip_reader). Pages
 * are fitted with white margins; tap the left third for the previous page, the right third for the next,
 * the middle for the info bar; swipes turn pages too. While viewing, the three keys belong to this page:
 * left = previous, right = next, middle = clean refresh, long middle = back to the list (the loop yields
 * the keys via app_ajie_score_wants_keys(), the same opening the reader uses for key page turns).
 * Interaction follows MobileSheets / forScore edge taps and KOReader's comic (CBZ) reading (ideas only).
 *
 * 冻结：render 只画图并记命中区；解码在翻页回调里做，render 只贴图。
 * Frozen: render paints and records hit areas only; decoding happens in the turn callbacks.
 */
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ajie_life.h"
#include "ajie_ui.h"
#include "app.h"
#include "esp_heap_caps.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "zip_reader.h"

#define SCORE_DIR AJ_SD_ROOT "/scores"
#define PIECE_MAX 80
#define PAGE_MAX 300
#define NAME_LEN 128
#define LIST_PER 9

typedef enum { V_LIST = 0, V_VIEW } view_t;

static view_t s_view;
static char (*s_pieces)[NAME_LEN];  // PSRAM：曲目名（文件夹或 .cbz）/ Piece names
static bool* s_is_cbz;
static int s_npieces, s_list_page;
static char (*s_pages)[NAME_LEN];   // PSRAM：页文件名或 zip 条目名 / Page file or entry names
static int* s_zip_idx;
static int s_npages, s_page, s_piece = -1, s_turns;
static zip_reader_t* s_zip;
static uint8_t* s_px;
static uint16_t s_w, s_h;
static bool s_overlay, s_failed;
static EpdRect s_rows[LIST_PER];

static void* psram(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

// 自然排序：数字段按数值比（page2 < page10）。/ Natural order: digit runs compare numerically.
static int natcmp(const char* a, const char* b) {
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a == '0') a++;
            while (*b == '0') b++;
            size_t na = 0, nb = 0;
            while (isdigit((unsigned char)a[na])) na++;
            while (isdigit((unsigned char)b[nb])) nb++;
            if (na != nb) return na < nb ? -1 : 1;
            int c = strncmp(a, b, na);
            if (c) return c;
            a += na;
            b += nb;
            continue;
        }
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb) return ca < cb ? -1 : 1;
        a++;
        b++;
    }
    return *a ? 1 : *b ? -1 : 0;
}

static int page_cmp(const void* x, const void* y) { return natcmp((const char*)x, (const char*)y); }

static bool is_cbz(const char* n) {
    const char* e = strrchr(n, '.');
    return e && (!strcasecmp(e, ".cbz") || !strcasecmp(e, ".zip"));
}

static void scan_pieces(void) {
    s_npieces = 0;
    if (!s_pieces) s_pieces = psram(sizeof(*s_pieces) * PIECE_MAX);
    if (!s_is_cbz) s_is_cbz = psram(sizeof(bool) * PIECE_MAX);
    if (!s_pieces || !s_is_cbz || !aj_life_card()) return;
    DIR* d = opendir(SCORE_DIR);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) && s_npieces < PIECE_MAX) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= NAME_LEN) continue;
        char path[256 + 48];  // 乐谱目录 + 最长 255 的文件名 / score folder + a name up to 255
        snprintf(path, sizeof(path), SCORE_DIR "/%s", e->d_name);
        struct stat st;
        if (stat(path, &st) != 0) continue;
        const bool dir = S_ISDIR(st.st_mode);
        if (!dir && !is_cbz(e->d_name)) continue;
        snprintf(s_pieces[s_npieces], NAME_LEN, "%.*s", NAME_LEN - 1, e->d_name);
        s_npieces++;
    }
    closedir(d);
    qsort(s_pieces, (size_t)s_npieces, NAME_LEN, page_cmp);
    for (int i = 0; i < s_npieces; i++) s_is_cbz[i] = is_cbz(s_pieces[i]);
}

static void close_piece(void) {
    zip_close(s_zip);
    s_zip = NULL;
    free(s_px);
    s_px = NULL;
    s_npages = 0;
}

static void load_page(void) {
    free(s_px);
    s_px = NULL;
    s_failed = true;
    if (s_page < 0 || s_page >= s_npages) return;
    if (s_zip) {
        const int idx = s_zip_idx[s_page];
        const size_t n = zip_entry_size(s_zip, idx);
        uint8_t* data = n && n <= 2u * 1024u * 1024u ? heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
        if (data && zip_extract(s_zip, idx, data, n) == ESP_OK) s_failed = !aj_photo_decode(data, n, &s_px, &s_w, &s_h);
        free(data);
    } else {
        char path[2 * NAME_LEN + 24];
        snprintf(path, sizeof(path), SCORE_DIR "/%s/%s", s_pieces[s_piece], s_pages[s_page]);
        s_failed = !aj_photo_load(path, &s_px, &s_w, &s_h);
    }
}

static bool open_piece(int i) {
    close_piece();
    if (!s_pages) s_pages = psram(sizeof(*s_pages) * PAGE_MAX);
    if (!s_zip_idx) s_zip_idx = psram(sizeof(int) * PAGE_MAX);
    if (!s_pages || !s_zip_idx) return false;
    char path[NAME_LEN + 24];
    snprintf(path, sizeof(path), SCORE_DIR "/%s", s_pieces[i]);
    if (s_is_cbz[i]) {
        if (zip_open(path, &s_zip) != ESP_OK || !s_zip) { s_zip = NULL; return false; }
        const int n = (int)zip_entry_count(s_zip);
        for (int k = 0; k < n && s_npages < PAGE_MAX; k++) {
            const char* name = zip_entry_name(s_zip, k);
            const char* leaf = name ? strrchr(name, '/') : NULL;
            leaf = leaf ? leaf + 1 : name;
            if (!name || !leaf[0] || !aj_is_image_name(leaf) || strlen(name) >= NAME_LEN || strstr(name, "__MACOSX")) continue;
            snprintf(s_pages[s_npages], NAME_LEN, "%s", name);
            s_zip_idx[s_npages++] = k;
        }
        // 名字和下标一起排：先排名字再按名字找回下标。/ Sort names, then look indices back up by name.
        qsort(s_pages, (size_t)s_npages, NAME_LEN, page_cmp);
        for (int p = 0; p < s_npages; p++) s_zip_idx[p] = zip_find(s_zip, s_pages[p]);
    } else {
        DIR* d = opendir(path);
        if (!d) return false;
        struct dirent* e;
        while ((e = readdir(d)) && s_npages < PAGE_MAX) {
            if (!aj_is_image_name(e->d_name) || strlen(e->d_name) >= NAME_LEN) continue;
            snprintf(s_pages[s_npages++], NAME_LEN, "%.*s", NAME_LEN - 1, e->d_name);
        }
        closedir(d);
        qsort(s_pages, (size_t)s_npages, NAME_LEN, page_cmp);
    }
    if (!s_npages) { close_piece(); return false; }
    if (s_piece != i) s_page = 0;
    s_piece = i;
    if (s_page >= s_npages) s_page = 0;
    load_page();
    return true;
}

static void render_list(uint8_t* fb) {
    char right[16];
    snprintf(right, sizeof(right), "%d 首", s_npieces);
    aj_header(fb, "乐谱", true, s_npieces ? right : NULL);
    if (!s_npieces) {
        const int cy = AJ_H / 2 - 160;
        aj_icon(fb, (AJ_W - 64) / 2, cy, AJ_ICON_LIBRARY, 64, AJ_INK, AJ_WHITE);
        aj_text_center_t(fb, AJ_W / 2, cy + 96, AJ_PX_H2, "还没有曲谱", true, AJ_T_INK, 15);
        aj_text_wrap_t(fb, AJ_MARGIN + 20, cy + 160, AJ_W - 2 * AJ_MARGIN - 40, AJ_PX_SMALL, AJ_PX_SMALL + 14,
                       "放进 TF 卡 scores 文件夹：每首一个文件夹（JPG / PNG 按文件名排序）或一个 CBZ", 4, false, AJ_T_INK, 15);
        return;
    }
    const int pages = (s_npieces + LIST_PER - 1) / LIST_PER;
    if (s_list_page >= pages) s_list_page = pages - 1;
    int y = AJ_BODY_TOP + 6;
    for (int k = 0; k < LIST_PER; k++) {
        const int i = s_list_page * LIST_PER + k;
        s_rows[k] = (EpdRect){ 0 };
        if (i >= s_npieces) continue;
        char name[NAME_LEN];
        snprintf(name, sizeof(name), "%s", s_pieces[i]);
        if (s_is_cbz[i]) { char* dot = strrchr(name, '.'); if (dot) *dot = 0; }
        y = aj_list_row(fb, y, AJ_ICON_LIBRARY, name, s_is_cbz[i] ? "CBZ" : i == s_piece ? "上次" : NULL, true,
                        k == LIST_PER - 1 || i == s_npieces - 1, &s_rows[k]);
    }
    if (pages > 1) aj_dots(fb, AJ_W / 2, AJ_H - 30, pages > 12 ? 12 : pages, s_list_page > 11 ? 11 : s_list_page);
}

static void render_view(uint8_t* fb) {
    if (s_px) aj_photo_blit(fb, (EpdRect){ 0, 0, AJ_W, AJ_H }, s_px, s_w, s_h, false);
    else if (s_failed) {
        aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 - 60, AJ_PX_BODY, "这一页打不开", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, AJ_H / 2, AJ_PX_SMALL, "PNG 需小于约 100 万像素，大图请用 JPG", false, AJ_T_INK, 15);
    }
    if (!s_overlay) return;
    // 信息条：返回、曲名、页码。/ Info bar: back, title, page number.
    EpdRect bar = { AJ_MARGIN, 24, AJ_W - 2 * AJ_MARGIN, 104 };
    aj_card(fb, bar);
    aj_icon(fb, bar.x + 22, bar.y + 28, AJ_ICON_BACK, 40, AJ_INK, AJ_WHITE);
    char pos[24], name[NAME_LEN];
    snprintf(pos, sizeof(pos), "%d / %d", s_page + 1, s_npages);
    snprintf(name, sizeof(name), "%s", s_piece >= 0 ? s_pieces[s_piece] : "");
    if (s_piece >= 0 && s_is_cbz[s_piece]) { char* dot = strrchr(name, '.'); if (dot) *dot = 0; }
    aj_text_fit_t(fb, bar.x + 84, bar.y + 30, bar.width - 260, AJ_PX_SMALL, name, true, AJ_T_INK, 15);
    aj_text_right_t(fb, bar.x + bar.width - 32, bar.y + 30, AJ_PX_SMALL, pos, true, AJ_T_INK, 15);
    aj_text_center_t(fb, AJ_W / 2, AJ_H - 60, AJ_PX_TINY, "点左右两侧或按左右键翻页", false, AJ_T_INK, 15);
}

static void score_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    if (s_view == V_VIEW) { render_view(fb); return; }
    aj_status_bar(fb, true);
    render_list(fb);
}

static void score_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_view = V_LIST;
    scan_pieces();
}

static void score_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    close_piece();
    s_view = V_LIST;
}

static void score_media_lost(app_ctx_t* ctx) {
    (void)ctx;
    close_piece();
    s_view = V_LIST;
    s_npieces = 0;
}

static app_redraw_t turn(int d) {
    if (s_npages < 2) return APP_REDRAW_NONE;
    const int p = s_page + d;
    if (p < 0 || p >= s_npages) return APP_REDRAW_NONE;
    s_page = p;
    s_overlay = false;
    load_page();
    // 每 8 页清一次残影，其余跟随刷新设置。/ Clean ghosting every 8 turns; otherwise follow the refresh setting.
    return ++s_turns % 8 == 0 ? APP_REDRAW_CLEAN : APP_REDRAW_FULL;
}

static void back_to_list(void) {
    close_piece();
    s_view = V_LIST;
}

static app_redraw_t score_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int x = ev->x0, y = ev->y0;
    if (s_view == V_VIEW) {
        if (ev->type == UI_GESTURE_SWIPE_L) return turn(1);
        if (ev->type == UI_GESTURE_SWIPE_R) return turn(-1);
        if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
        if (s_overlay && y < 140 && x < AJ_MARGIN + 140) { back_to_list(); return APP_REDRAW_FULL; }
        if (x < AJ_W / 3) return turn(-1);
        if (x >= AJ_W * 2 / 3) return turn(1);
        s_overlay = !s_overlay;
        return APP_REDRAW_PAGE;
    }
    const int pages = s_npieces ? (s_npieces + LIST_PER - 1) / LIST_PER : 1;
    if (ev->type == UI_GESTURE_SWIPE_U && s_list_page + 1 < pages) { s_list_page++; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && s_list_page > 0) { s_list_page--; return APP_REDRAW_PAGE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    for (int k = 0; k < LIST_PER; k++) {
        const int i = s_list_page * LIST_PER + k;
        if (i < s_npieces && s_rows[k].height && ui_rect_hit(s_rows[k], x, y)) {
            if (!open_piece(i)) return APP_REDRAW_NONE;
            s_view = V_VIEW;
            s_overlay = true;
            return APP_REDRAW_FULL;
        }
    }
    return APP_REDRAW_NONE;
}

// 只有看谱时主循环才会把三键交过来。/ The loop only hands the keys over while viewing.
static app_redraw_t score_key(app_ctx_t* ctx, int key) {
    (void)ctx;
    if (key == UI_KEY_1) return turn(-1);
    if (key == UI_KEY_3) return turn(1);
    if (key == UI_KEY_2) return APP_REDRAW_CLEAN;
    return APP_REDRAW_NONE;
}

static app_redraw_t score_key_long(app_ctx_t* ctx, int key) {
    (void)ctx;
    if (key != UI_KEY_2 || s_view != V_VIEW) return APP_REDRAW_NONE;
    back_to_list();
    return APP_REDRAW_FULL;
}

bool app_ajie_score_wants_keys(void) { return s_view == V_VIEW && s_npages > 0; }

const app_desc_t app_ajie_score = {
    .title = "乐谱 Scores",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .blocks_idle_sleep = true,  // 演奏时可能很久不碰屏 / Playing may leave the screen untouched for long
    .on_enter = score_enter,
    .on_exit = score_exit,
    .on_media_lost = score_media_lost,
    .render = score_render,
    .on_gesture = score_gesture,
    .on_key = score_key,
    .on_key_long = score_key_long,
};
