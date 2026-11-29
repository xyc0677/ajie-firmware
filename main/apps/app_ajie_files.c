/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 文件：浏览 TF 卡和内置存储的目录，列出文件夹和文件（带大小）。点 EPUB / TXT 直接开书，
 * 点 JPG / PNG 全屏预览，长按弹出确认卡后删除（文件夹只删空的）。左右滑翻页。
 *
 * AJie files: browse the TF card and internal storage, listing folders and files with sizes. Tap an
 * EPUB / TXT to read it, a JPG / PNG to preview it full screen; long-press for a delete confirmation
 * (folders only when empty). Swipe left / right to page.
 *
 * 冻结：删除一定要确认；不做重命名；隐藏以点开头的文件。
 * Frozen: Deletion always asks first; no rename; dot files stay hidden.
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ajie_common.h"
#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "display.h"
#include "app.h"
#include "book_image.h"
#include "book_store.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "read_pico_sd.h"
#include "settings.h"
#include "ttf_font.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

static const char* TAG = "ajie_files";

#define MAX_ENTRIES 400
#define NAME_LEN 256
#define PATH_LEN BOOK_STORE_PATH_MAX
#define IMAGE_MAX (2u * 1024u * 1024u)
#define PATH_Y (AJ_BODY_TOP + 4)
#define LIST_Y (AJ_BODY_TOP + 48)
#define ROWS ((AJ_H - 80 - LIST_Y) / AJ_ROW_H)

typedef enum { K_DIR, K_BOOK, K_IMAGE, K_FONT, K_OTHER } kind_t;

typedef struct {
    char name[NAME_LEN];
    uint32_t size;
    uint8_t kind;
} entry_t;

static entry_t* s_entries;  // PSRAM
static int s_count, s_page;
static bool s_truncated;
static char s_path[PATH_LEN];  ///< 空 = 选存储 / Empty = pick a storage
static int s_confirm = -1;     ///< 等待确认删除的条目 / Entry awaiting delete confirmation
static char s_toast[96];
static EpdRect s_hit[16];
static EpdRect s_shelf_btn;  ///< “设为书架”按钮 / The "set as shelf" button
// 预览 / Preview
static bool s_preview;
static uint8_t* s_px;
static uint16_t s_w, s_h;
static char s_preview_name[NAME_LEN];

/* ---- 工具 / Helpers ---- */

static const char* ext_of(const char* n) {
    const char* e = strrchr(n, '.');
    return e ? e : "";
}

static kind_t kind_of(const char* n) {
    const char* e = ext_of(n);
    if (!strcasecmp(e, ".epub") || !strcasecmp(e, ".txt")) return K_BOOK;
    if (!strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg") || !strcasecmp(e, ".png")) return K_IMAGE;
    if (!strcasecmp(e, ".ttf")) return K_FONT;
    return K_OTHER;
}

static aj_icon_t icon_of(kind_t k) {
    switch (k) {
        case K_DIR: return AJ_ICON_STORAGE;
        case K_BOOK: return AJ_ICON_LIBRARY;
        case K_IMAGE: return AJ_ICON_PHOTO;
        case K_FONT: return AJ_ICON_FONT;
        default: return AJ_ICON_INFO;
    }
}

static void fmt_size(char* out, size_t n, uint64_t b) {
    if (b < 1024) snprintf(out, n, "%u B", (unsigned)b);
    else if (b < 1024 * 1024) snprintf(out, n, "%u KB", (unsigned)((b + 1023) / 1024));
    else if (b < 1024ull * 1024 * 1024)
        snprintf(out, n, "%u.%u MB", (unsigned)(b >> 20), (unsigned)((b & 0xFFFFF) * 10 >> 20));
    else snprintf(out, n, "%u.%u GB", (unsigned)(b >> 30), (unsigned)((b & 0x3FFFFFFF) * 10 >> 30));
}

// 最多拷 max 字节，不切断 UTF-8 字符，截断时加省略号。/ Copy up to max bytes without splitting UTF-8; ellipsis when cut.
static void utf8_clip(char* out, size_t n, const char* src, size_t max) {
    size_t len = strlen(src);
    if (max > n - 4) max = n - 4;
    if (len <= max) { snprintf(out, n, "%s", src); return; }
    while (max > 0 && ((unsigned char)src[max] & 0xC0) == 0x80) max--;
    memcpy(out, src, max);
    memcpy(out + max, "…", 4);
}

static bool sd_mounted(void) {
    read_pico_sd_info_t sd = {0};
    return read_pico_sd_get_info(&sd) == ESP_OK && sd.mounted;
}

static bool join(char* out, size_t n, const char* dir, const char* name) {
    int w = snprintf(out, n, "%s/%s", dir, name);
    return w > 0 && (size_t)w < n;
}

static int entry_cmp(const void* a, const void* b) {
    const entry_t* x = a;
    const entry_t* y = b;
    if ((x->kind == K_DIR) != (y->kind == K_DIR)) return x->kind == K_DIR ? -1 : 1;
    return strcasecmp(x->name, y->name);
}

/* ---- 目录 / Directory ---- */

static int pages(void) {
    int items = s_path[0] ? s_count : 2;
    int p = (items + ROWS - 1) / ROWS;
    return p < 1 ? 1 : p;
}

static void scan(void) {
    s_count = 0;
    s_truncated = false;
    if (!s_path[0] || !s_entries) return;
    DIR* d = opendir(s_path);
    if (!d) {
        snprintf(s_toast, sizeof(s_toast), "打不开这个文件夹");
        return;
    }
    struct dirent* e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        if (s_count >= MAX_ENTRIES) { s_truncated = true; break; }
        if (strlen(e->d_name) >= NAME_LEN) continue;
        entry_t* it = &s_entries[s_count];
        snprintf(it->name, sizeof(it->name), "%s", e->d_name);
        char p[PATH_LEN];
        struct stat st;
        bool ok = join(p, sizeof(p), s_path, e->d_name) && stat(p, &st) == 0;
        bool dir = ok ? S_ISDIR(st.st_mode) : e->d_type == DT_DIR;
        it->kind = dir ? K_DIR : (uint8_t)kind_of(e->d_name);
        it->size = ok && !dir ? (uint32_t)st.st_size : 0;
        s_count++;
    }
    closedir(d);
    if (s_count > 1) qsort(s_entries, (size_t)s_count, sizeof(entry_t), entry_cmp);
    if (s_page >= pages()) s_page = pages() - 1;
}

static void go(const char* path) {
    snprintf(s_path, sizeof(s_path), "%s", path);
    s_page = 0;
    s_confirm = -1;
    scan();
}

static void go_up(void) {
    char* slash = strrchr(s_path, '/');
    // /sdcard、/flash 再往上回到选存储。/ Above /sdcard or /flash goes back to the storage picker.
    if (!slash || slash == s_path) { s_path[0] = 0; s_page = 0; s_count = 0; return; }
    *slash = 0;
    s_page = 0;
    scan();
}

/* ---- 预览 / Preview ---- */

static void preview_free(void) {
    free(s_px);
    s_px = NULL;
    s_preview = false;
}

static bool preview_load(const char* path) {
    preview_free();
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= 0 || (uint64_t)st.st_size > IMAGE_MAX) return false;
    uint8_t* data = heap_caps_malloc((size_t)st.st_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    FILE* f = data ? fopen(path, "rb") : NULL;
    bool ok = f && fread(data, (size_t)st.st_size, 1, f) == 1;
    if (f) fclose(f);
    if (ok) ok = book_image_decode(data, (size_t)st.st_size, 648u * 1000u, &s_px, &s_w, &s_h) && s_px;
    free(data);
    if (!ok) { free(s_px); s_px = NULL; return false; }
    s_preview = true;
    return true;
}

// 等比缩放居中，整张图都显示（逐行近邻）。/ Fit the whole image, centered (nearest neighbour per row).
static void blit_fit(uint8_t* fb) {
    display_note_image_page(1000);
    if (!s_px || !s_w || !s_h) return;
    int dw = AJ_W, dh = (int)((int64_t)s_h * AJ_W / s_w);
    if (dh > AJ_H) { dh = AJ_H; dw = (int)((int64_t)s_w * AJ_H / s_h); }
    if (dw < 1 || dh < 1) return;
    uint8_t* row = heap_caps_malloc((size_t)dw, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!row) return;
    const int ox = (AJ_W - dw) / 2, oy = (AJ_H - dh) / 2;
    for (int y = 0; y < dh; y++) {
        int sy = (int)((int64_t)y * s_h / dh);
        for (int x = 0; x < dw; x++) row[x] = s_px[sy * s_w + (int)((int64_t)x * s_w / dw)];
        aj_blit_gray(fb, ox, oy + y, dw, 1, row, dw);
    }
    free(row);
}

/* ---- 删除 / Delete ---- */

static EpdRect dlg_rect(void) { return (EpdRect){ AJ_MARGIN, AJ_H / 2 - 200, AJ_W - 2 * AJ_MARGIN, 400 }; }

static EpdRect dlg_btn(int i) {
    EpdRect d = dlg_rect();
    const int w = (d.width - 32 * 2 - 24) / 2;
    return (EpdRect){ d.x + 32 + i * (w + 24), d.y + d.height - 124, w, 92 };
}

static bool in_book_root(const char* path) {
    const char* name = NULL;
    if (!strncmp(path, "/sdcard/books/", 14)) name = path + 14;
    else if (!strncmp(path, "/flash/books/", 13)) name = path + 13;
    return name && !strchr(name, '/');
}

static void do_delete(int i) {
    const entry_t* it = &s_entries[i];
    char p[PATH_LEN];
    if (!join(p, sizeof(p), s_path, it->name)) return;
    char shown[64];
    utf8_clip(shown, sizeof(shown), it->name, 45);
    bool ok;
    if (it->kind == K_DIR) {
        ok = rmdir(p) == 0;
        if (!ok) { snprintf(s_toast, sizeof(s_toast), "文件夹不是空的，先删里面的文件"); return; }
    } else {
        // 删正在用的字体前先把用它的槽切回内置。/ Switch slots using the font to built-in before deleting it.
        if (it->kind == K_FONT) ttf_font_forget_path(p);
        if (it->kind == K_BOOK && in_book_root(p)) {
            // 书架里的书走书库删除，连阅读进度一起清。/ Shelf books go through the store so progress is cleared too.
            bool removed = false;
            esp_err_t err = book_store_delete(p, &removed);
            ok = removed;
            if (!removed) ESP_LOGW(TAG, "delete %s: %s", p, esp_err_to_name(err));
        } else {
            ok = unlink(p) == 0;
        }
        if (ok && it->kind == K_BOOK) book_store_notify_changed();
    }
    if (ok) snprintf(s_toast, sizeof(s_toast), "已删除「%s」", shown);
    else snprintf(s_toast, sizeof(s_toast), "删除失败，请重试");
    scan();
}

/* ---- 绘制 / Drawing ---- */

static void draw_row(uint8_t* fb, int y, aj_icon_t icon, const char* label, const char* value, bool chevron,
                     bool last) {
    const int cy = y + AJ_ROW_H / 2;
    int x = AJ_MARGIN;
    aj_icon(fb, x, cy - 20, icon, 40, AJ_INK, AJ_WHITE);
    x += 64;
    int xr = AJ_W - AJ_MARGIN;
    if (chevron) {
        aj_icon(fb, xr - 30, cy - 20, AJ_ICON_CHEVRON, 40, AJ_INK, AJ_WHITE);
        xr -= 44;
    }
    int vw = 0;
    if (value) {
        vw = aj_text_w(AJ_PX_SMALL, value, false) + 20;
        aj_text_right_t(fb, xr, cy - AJ_PX_SMALL / 2 - 2, AJ_PX_SMALL, value, false, AJ_T_INK, 15);
    }
    aj_text_fit_t(fb, x, cy - AJ_PX_BODY / 2 - 3, xr - vw - x, AJ_PX_BODY, label, false, AJ_T_INK, 15);
    if (!last) aj_hline(fb, x, y + AJ_ROW_H - 1, AJ_W - AJ_MARGIN - x, AJ_LINE);
}

static void render_roots(uint8_t* fb) {
    char v[40] = "未插卡";
    read_pico_sd_info_t sd = {0};
    if (read_pico_sd_get_info(&sd) == ESP_OK && sd.mounted) {
        char a[16];
        fmt_size(a, sizeof(a), sd.free_bytes);
        snprintf(v, sizeof(v), "可用 %s", a);
    }
    draw_row(fb, LIST_Y, AJ_ICON_STORAGE, "TF 卡", v, true, false);
    s_hit[0] = (EpdRect){ 0, LIST_Y, AJ_W, AJ_ROW_H };
    char f[40] = "";
    if (book_store_flash_ready()) {
        book_store_root_t r = { .path = "/flash/books", .is_flash = true };
        char a[16];
        fmt_size(a, sizeof(a), book_store_free_bytes(&r));
        snprintf(f, sizeof(f), "可用 %s", a);
    }
    draw_row(fb, LIST_Y + AJ_ROW_H, AJ_ICON_STORAGE, "内置存储", f[0] ? f : NULL, true, true);
    s_hit[1] = (EpdRect){ 0, LIST_Y + AJ_ROW_H, AJ_W, AJ_ROW_H };
}

// 当前文件夹是否在书库目录里（已自动上架）。/ Is the folder already inside a library root (shelved automatically)?
static bool in_library_root(const char* p) {
    return (!strncmp(p, "/sdcard/books", 13) && (p[13] == 0 || p[13] == '/')) ||
           (!strncmp(p, "/flash/books", 12) && (p[12] == 0 || p[12] == '/'));
}

static void render_dir(uint8_t* fb) {
    const bool is_shelf = !strcmp(ajie_prefs_shelf_dir(), s_path);
    const char* label = is_shelf ? "取消书架" : "设为书架";
    s_shelf_btn = in_library_root(s_path) ? (EpdRect){0} : (EpdRect){ AJ_W - AJ_MARGIN - 176, PATH_Y - 6, 176, 44 };
    if (s_shelf_btn.width) {
        aj_fill(fb, s_shelf_btn, is_shelf ? AJ_INK : AJ_WHITE);
        aj_round_stroke(fb, s_shelf_btn, 0, 2, AJ_INK);
        aj_text_center_t(fb, s_shelf_btn.x + s_shelf_btn.width / 2, s_shelf_btn.y + 7, AJ_PX_SMALL, label, true,
                         is_shelf ? 15 : AJ_T_INK, is_shelf ? 0 : 15);
    }
    aj_text_fit_t(fb, AJ_MARGIN, PATH_Y, AJ_W - 2 * AJ_MARGIN - (s_shelf_btn.width ? 196 : 0), AJ_PX_TINY, s_path, false, AJ_T_INK, 15);
    if (s_count == 0) {
        const int cy = AJ_H / 2 - 120;
        aj_icon(fb, (AJ_W - 64) / 2, cy, AJ_ICON_STORAGE, 64, AJ_INK, AJ_WHITE);
        aj_text_center_t(fb, AJ_W / 2, cy + 96, AJ_PX_H2, "空文件夹", true, AJ_T_INK, 15);
        return;
    }
    const int rows = ROWS;
    int y = LIST_Y;
    for (int k = 0; k < rows && k < 16; k++) {
        int i = s_page * rows + k;
        if (i >= s_count) break;
        const entry_t* it = &s_entries[i];
        char v[16];
        if (it->kind != K_DIR) fmt_size(v, sizeof(v), it->size);
        draw_row(fb, y, icon_of(it->kind), it->name, it->kind == K_DIR ? NULL : v, it->kind == K_DIR,
                 k == rows - 1 || i == s_count - 1);
        s_hit[k] = (EpdRect){ 0, y, AJ_W, AJ_ROW_H };
        y += AJ_ROW_H;
    }
    aj_dots(fb, AJ_W / 2, AJ_H - 46, pages(), s_page);
}

static void render_confirm(uint8_t* fb) {
    const entry_t* it = &s_entries[s_confirm];
    EpdRect d = dlg_rect();
    aj_fill(fb, (EpdRect){ d.x - 12, d.y - 12, d.width + 24, d.height + 24 }, AJ_WHITE);
    aj_card(fb, d);
    aj_round_stroke(fb, d, aj_style() == 0 ? 0 : 8, 3, AJ_INK);
    aj_text_t(fb, d.x + 32, d.y + 40, AJ_PX_H2, it->kind == K_DIR ? "删除这个文件夹？" : "删除这个文件？", true,
              AJ_T_INK, 15);
    aj_text_wrap_t(fb, d.x + 32, d.y + 110, d.width - 64, AJ_PX_BODY, AJ_PX_BODY + 12, it->name, 2, true, AJ_T_INK, 15);
    aj_text_t(fb, d.x + 32, d.y + 206, AJ_PX_SMALL, "删除后不能恢复", false, AJ_T_INK, 15);
    aj_button(fb, dlg_btn(0), "取消", false);
    aj_button(fb, dlg_btn(1), "删除", true);
}

static void files_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    if (s_preview) {
        blit_fit(fb);
        EpdRect bar = { AJ_MARGIN, AJ_H - 150, AJ_W - 2 * AJ_MARGIN, 110 };
        aj_card(fb, bar);
        aj_icon(fb, bar.x + 24, bar.y + 30, AJ_ICON_BACK, 40, AJ_INK, AJ_WHITE);
        aj_text_fit_t(fb, bar.x + 90, bar.y + 34, bar.width - 120, AJ_PX_SMALL, s_preview_name, false, AJ_T_INK, 15);
        return;
    }
    aj_status_bar(fb, true);
    memset(s_hit, 0, sizeof(s_hit));
    const char* title = "文件";
    if (s_path[0]) {
        const char* slash = strrchr(s_path, '/');
        title = !strcmp(s_path, "/sdcard") ? "TF 卡" : !strcmp(s_path, "/flash") ? "内置存储" : slash ? slash + 1 : s_path;
    }
    char right[24] = "";
    if (s_path[0]) snprintf(right, sizeof(right), s_truncated ? "%d+ 项" : "%d 项", s_count);
    // 标题太长就截短。/ Shorten long titles.
    char t[48];
    utf8_clip(t, sizeof(t), title, 30);
    aj_header(fb, t, true, right[0] ? right : NULL);
    if (s_path[0]) render_dir(fb);
    else render_roots(fb);
    if (s_confirm >= 0 && s_confirm < s_count) render_confirm(fb);
    ajie_toast_draw(fb, s_toast);
}

/* ---- 生命周期与手势 / Lifecycle and gestures ---- */

static void files_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_entries) s_entries = heap_caps_malloc(sizeof(entry_t) * MAX_ENTRIES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_confirm = -1;
    s_preview = false;
    if (!ajie_toast_take(s_toast, sizeof(s_toast))) s_toast[0] = 0;
    // 回到本页时（比如看完书）停在原来的文件夹。/ Coming back (e.g. after reading) keeps the folder.
    if (s_path[0] && !strncmp(s_path, "/sdcard", 7) && !sd_mounted()) s_path[0] = 0;
    if (s_path[0]) {
        int page = s_page;
        scan();
        s_page = page < pages() ? page : 0;
    }
}

static void files_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    preview_free();
    // 列表缓冲约 100 KB PSRAM，离页释放给阅读器。/ Free the ~100 KB PSRAM list for the reader.
    free(s_entries);
    s_entries = NULL;
    s_count = 0;
}

static void files_media_lost(app_ctx_t* ctx) {
    (void)ctx;
    preview_free();
    s_confirm = -1;
    if (!strncmp(s_path, "/sdcard", 7)) {
        s_path[0] = 0;
        s_count = 0;
        snprintf(s_toast, sizeof(s_toast), "TF 卡不可用");
    }
}

static app_redraw_t open_entry(app_ctx_t* ctx, int i) {
    const entry_t* it = &s_entries[i];
    char p[PATH_LEN];
    if (!join(p, sizeof(p), s_path, it->name)) { snprintf(s_toast, sizeof(s_toast), "路径太长"); return APP_REDRAW_PAGE; }
    switch (it->kind) {
        case K_DIR: go(p); return APP_REDRAW_PAGE;
        case K_BOOK:
            app_book_open_direct(p);
            ctx->request_app = &app_book;
            return APP_REDRAW_NONE;
        case K_IMAGE:
            snprintf(s_preview_name, sizeof(s_preview_name), "%s", it->name);
            if (!preview_load(p)) {
                snprintf(s_toast, sizeof(s_toast), it->size > IMAGE_MAX ? "图片太大（限 2 MB）" : "这张图片打不开");
                return APP_REDRAW_PAGE;
            }
            return APP_REDRAW_FULL;
        case K_FONT: snprintf(s_toast, sizeof(s_toast), "字体请在「字体」里选用"); return APP_REDRAW_PAGE;
        default: snprintf(s_toast, sizeof(s_toast), "不支持打开这种文件"); return APP_REDRAW_PAGE;
    }
}

static int row_at(uint16_t x, uint16_t y) {
    for (int k = 0; k < 16; k++)
        if (s_hit[k].height && ui_rect_hit(s_hit[k], x, y)) return k;
    return -1;
}

static app_redraw_t files_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (s_preview) {
        if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
        preview_free();
        return APP_REDRAW_FULL;
    }
    if (s_confirm >= 0) {
        if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
        if (ui_rect_hit(dlg_btn(1), ev->x0, ev->y0)) {
            int i = s_confirm;
            s_confirm = -1;
            do_delete(i);
            return APP_REDRAW_CLEAN;
        }
        if (ui_rect_hit(dlg_btn(0), ev->x0, ev->y0) || !ui_rect_hit(dlg_rect(), ev->x0, ev->y0)) {
            s_confirm = -1;
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    bool had_toast = s_toast[0] != 0;
    if (ev->type == UI_GESTURE_SWIPE_L || ev->type == UI_GESTURE_SWIPE_R) {
        int next = s_page + (ev->type == UI_GESTURE_SWIPE_L ? 1 : -1);
        if (next < 0 || next >= pages()) return APP_REDRAW_NONE;
        s_page = next;
        s_toast[0] = 0;
        return APP_REDRAW_PAGE;
    }
    if (ev->type == UI_GESTURE_LONG_PRESS && s_path[0]) {
        int k = row_at(ev->x0, ev->y0);
        int i = k >= 0 ? s_page * ROWS + k : -1;
        if (i >= 0 && i < s_count) {
            s_toast[0] = 0;
            s_confirm = i;
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    s_toast[0] = 0;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) {
        if (!s_path[0]) { ctx->request_return = true; return APP_REDRAW_NONE; }
        go_up();
        return APP_REDRAW_PAGE;
    }
    if (s_path[0] && s_shelf_btn.width && ui_rect_hit(s_shelf_btn, ev->x0, ev->y0)) {
        if (!strcmp(ajie_prefs_shelf_dir(), s_path)) {
            ajie_prefs_set_shelf_dir("");
            snprintf(s_toast, sizeof(s_toast), "已取消指定书架目录");
        } else {
            ajie_prefs_set_shelf_dir(s_path);
            // 路径太长（≥96 字节）时设置会被拒绝，别报成功。/ A path of 96+ bytes is rejected; do not report success.
            if (strcmp(ajie_prefs_shelf_dir(), s_path)) snprintf(s_toast, sizeof(s_toast), "路径太长，没能设为书架");
            else snprintf(s_toast, sizeof(s_toast), "已设为书架目录，回书架可见");
        }
        ajie_library_invalidate();
        return APP_REDRAW_PAGE;
    }
    int k = row_at(ev->x0, ev->y0);
    if (k < 0) return had_toast ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
    if (!s_path[0]) {
        if (k == 0) {
            if (!sd_mounted()) { snprintf(s_toast, sizeof(s_toast), "没有 TF 卡"); return APP_REDRAW_PAGE; }
            go("/sdcard");
        } else if (k == 1) {
            if (!book_store_flash_ready()) {
                // 第一次进内置存储要先挂载。/ Mount internal storage on first use.
                book_store_root_t roots[2];
                int n = 0;
                book_store_roots(roots, &n);
            }
            if (!book_store_flash_ready()) { snprintf(s_toast, sizeof(s_toast), "内置存储不可用"); return APP_REDRAW_PAGE; }
            go("/flash");
        }
        return APP_REDRAW_PAGE;
    }
    int i = s_page * ROWS + k;
    if (i < 0 || i >= s_count) return APP_REDRAW_NONE;
    return open_entry(ctx, i);
}

const app_desc_t app_ajie_files = {
    .title = "文件 Files",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = files_enter,
    .on_exit = files_exit,
    .on_media_lost = files_media_lost,
    .render = files_render,
    .on_gesture = files_gesture,
};
