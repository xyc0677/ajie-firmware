/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 公式速查：数学、物理、化学常用公式（初中到高中），按学科 → 章节 → 条目浏览，可按标题搜索（汉字、全拼或首字母，
 * 用 read_pico_search）。数据是 AJie 自己整理的文本（tools/ajie_study_data/formula，CC BY 4.0），放 TF 卡
 * /sdcard/study/formula，可在本页下载。排版标记：^2 / ^{n+1} 上标，_1 / _{n} 下标，\bar{x} 上划线；
 * 正文用 TF 卡阅读字体画（希腊字母、根号等内置字库没有）。
 *
 * AJie formula reference: common mathematics, physics and chemistry formulas (junior to senior school), browsed by
 * subject, chapter and entry, with a title search (Hanzi, full pinyin or initials via read_pico_search). The data is
 * AJie's own text (tools/ajie_study_data/formula, CC BY 4.0) in /sdcard/study/formula, downloadable here. Markup:
 * ^2 / ^{n+1} superscript, _1 / _{n} subscript, \bar{x} overline; the body uses the TF reading font (the built-in
 * font lacks Greek letters, radicals and so on).
 *
 * 冻结：三本全读进 PSRAM（各 ≤ 256 KB），原地切开；render 只画图并记命中区。
 * Frozen: All three files are read into PSRAM (256 KB each at most) and split in place; render only paints and
 * records hit areas.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_study.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_transfer.h"
#include "read_pico_search.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

extern const app_desc_t app_transfer;

#define SUBJECTS 3
#define CHAP_MAX 96
#define ENT_MAX 640
#define ROWS_PER_PAGE 8
#define RESULTS 6

static const char* const k_files[SUBJECTS] = { "math.txt", "physics.txt", "chemistry.txt" };
static const char* const k_names[SUBJECTS] = { "数学", "物理", "化学" };

typedef struct { const char* name; int subj; int first, count; } chap_t;
typedef struct { const char* title; const char* body; int chap; } ent_t;

typedef enum { V_SUBJ, V_CHAP, V_ENTS, V_ENTRY, V_SEARCH, V_NO_WIFI, V_DOWNLOAD } view_t;
enum {
    ID_NONE = 0, ID_SEARCH, ID_DL, ID_MAIN, ID_PREV, ID_NEXT, ID_DEL, ID_CLR,
    ID_SUBJ0 = 10, ID_ROW0 = 20, ID_KEY0 = 100, ID_RES0 = 200,
};

static view_t s_view;
static char s_msg[96];
static char* s_buf[SUBJECTS];   ///< PSRAM
static chap_t* s_chap;          ///< PSRAM
static ent_t* s_ent;            ///< PSRAM
static int s_chap_n, s_ent_n;
static int s_subj, s_cur_chap, s_cur_ent, s_page, s_body_skip;
static bool s_body_more;
static char s_query[40];
static int s_res[RESULTS], s_res_n;
static view_t s_from;           ///< 条目页从哪来 / Where the entry page came from

#define CARD_Y (AJ_BODY_TOP + 10)
#define BODY_PX 34
#define BODY_LH 58

/* ---- 数据 / Data ---- */

static void unload(void) {
    for (int i = 0; i < SUBJECTS; i++) { free(s_buf[i]); s_buf[i] = NULL; }
    s_chap_n = s_ent_n = 0;
}

// "## 章" 开章，"### 条目" 开条目，其余是条目正文；"#" 开头的其他行是注释。
// "## " starts a chapter, "### " an entry, other lines are the entry body; other "#" lines are comments.
static void parse(int subj) {
    char* line = s_buf[subj];
    ent_t* cur = NULL;
    char* body_end = NULL;
    while (line && *line) {
        char* nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char* cr = strchr(line, '\r');
        if (cr) *cr = 0;
        if (!strncmp(line, "## ", 3) && strncmp(line, "### ", 4)) {
            if (body_end) *body_end = 0;
            body_end = NULL;
            cur = NULL;
            if (s_chap_n < CHAP_MAX) s_chap[s_chap_n++] = (chap_t){ line + 3, subj, s_ent_n, 0 };
        } else if (!strncmp(line, "### ", 4)) {
            if (body_end) *body_end = 0;
            body_end = NULL;
            cur = NULL;
            if (s_chap_n && s_chap[s_chap_n - 1].subj == subj && s_ent_n < ENT_MAX) {
                cur = &s_ent[s_ent_n++];
                *cur = (ent_t){ line + 4, NULL, s_chap_n - 1 };
                s_chap[s_chap_n - 1].count++;
            }
        } else if (line[0] != '#' && line[0] && cur) {
            // 正文行原地连成一段：把上一行末尾的 \0 改回 \n（文件须是 LF 换行）。
            // Body lines join in place: the previous line's NUL turns back into '\n' (LF files only).
            if (!cur->body) cur->body = line;
            else if (body_end && body_end + 1 == line) *body_end = '\n';
            body_end = line + strlen(line);
        }
        if (!nl) break;
        line = nl + 1;
    }
    if (body_end) *body_end = 0;
}

static void load(void) {
    unload();
    if (!s_chap) s_chap = ajs_alloc(CHAP_MAX * sizeof(chap_t));
    if (!s_ent) s_ent = ajs_alloc(ENT_MAX * sizeof(ent_t));
    if (!s_chap || !s_ent) return;
    for (int i = 0; i < SUBJECTS; i++) {
        char p[128];
        snprintf(p, sizeof(p), AJS_FORMULA_DIR "/%s", k_files[i]);
        s_buf[i] = ajs_read_file(p, 256 * 1024, NULL);
        if (s_buf[i]) parse(i);
    }
}

static bool have(int subj) { return s_buf[subj] != NULL; }

static int subj_chapters(int subj, int* first) {
    int n = 0;
    *first = -1;
    for (int i = 0; i < s_chap_n; i++)
        if (s_chap[i].subj == subj) { if (*first < 0) *first = i; n++; }
    return n;
}

/* ---- 排版：上下标与上划线 / Layout: scripts and overlines ---- */

// 取下一个排版单元：普通字一个码位；^x / _x / ^{...} / _{...} / \bar{...} 一组。返回种类 0 普通 1 上标 2 下标 3 上划线。
// Next layout unit: one code point, or a ^/_/\bar group. Returns 0 normal, 1 superscript, 2 subscript, 3 overline.
static int next_unit(const char** p, char* out, size_t n) {
    const char* s = *p;
    int kind = 0;
    if ((*s == '^' || *s == '_') && s[1]) { kind = *s == '^' ? 1 : 2; s++; }
    else if (!strncmp(s, "\\bar{", 5)) { kind = 3; s += 4; }
    size_t k = 0;
    if (kind && *s == '{') {
        s++;
        while (*s && *s != '}' && k + 1 < n) out[k++] = *s++;
        if (*s == '}') s++;
    } else if (!kind && ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z'))) {
        // 连续英文字母当一个词，不在中间折行。/ A run of Latin letters is one word; no wrapping inside it.
        while (((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z')) && k + 1 < n) out[k++] = *s++;
    } else {
        const char* c0 = s;
        ajs_u8_next(&s);
        while (c0 < s && k + 1 < n) out[k++] = *c0++;
    }
    out[k] = 0;
    *p = s;
    return kind;
}

// 画一行带标记的文字，按宽度折行（最多 max_rows 行，超出不画）；draw=false 只量。返回下一行 y。
// Draw one marked-up line wrapped to width (max_rows rows, the rest dropped); draw=false only measures. Returns next y.
static int rich_line(uint8_t* fb, int x0, int y, int w, int px, int lh, const char* s, bool draw, int max_rows) {
    const int sp = px * 3 / 5;
    int x = x0, rows = 1;
    char u[48];
    while (*s) {
        const int kind = next_unit(&s, u, sizeof(u));
        const int size = kind == 1 || kind == 2 ? sp : px;
        const int uw = aj_text_w(size, u, false);
        if (x + uw > x0 + w && x > x0) {
            if (++rows > max_rows) break;
            x = x0;
            y += lh;
        }
        if (draw) {
            const int yy = kind == 1 ? y - px / 8 : kind == 2 ? y + px * 9 / 20 : y;
            aj_text_t(fb, x, yy, size, u, false, AJ_T_INK, 15);
            if (kind == 3) aj_fill(fb, (EpdRect){ x + 1, y - 1, uw - 2, 2 }, AJ_INK);
        }
        x += uw + (kind == 1 || kind == 2 ? 1 : 0);
    }
    return y + lh;
}

/* ---- 绘制 / Drawing ---- */

static void list_row(uint8_t* fb, int k, const char* title, const char* sub, bool rich, int id) {
    const int sh = ajs_shade();
    EpdRect c = { AJ_MARGIN, CARD_Y + k * 106, AJ_W - 2 * AJ_MARGIN, 94 };
    aj_card(fb, c);
    ajs_hit(c, id);
    const int x = c.x + 24, xr = c.x + c.width - sh - 20;
    aj_text_fit_t(fb, x, c.y + (sub ? 10 : 26), xr - 50 - x, AJ_PX_BODY, title, true, AJ_T_INK, 15);
    if (sub && rich) rich_line(fb, x, c.y + 54, xr - 50 - x, AJ_PX_TINY, 30, sub, true, 1);
    else if (sub) aj_text_fit_t(fb, x, c.y + 52, xr - 50 - x, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
    aj_icon(fb, xr - 40, c.y + (c.height - sh - 40) / 2, AJ_ICON_CHEVRON, 40, AJ_INK, AJ_WHITE);
}

static void pager(uint8_t* fb, int total) {
    const int pages = (total + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE;
    if (pages <= 1) return;
    char t[64];
    snprintf(t, sizeof(t), "%d / %d 页 · 上下滑动翻页", s_page + 1, pages);
    aj_text_center_t(fb, AJ_W / 2, CARD_Y + ROWS_PER_PAGE * 106 + 8, AJ_PX_TINY, t, false, AJ_T_INK, 15);
}

static void render_subj(uint8_t* fb) {
    const int sh = ajs_shade();
    int y = CARD_Y;
    bool any_missing = false;
    for (int i = 0; i < SUBJECTS; i++) {
        EpdRect c = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 150 };
        y += 170;
        if (i == 0) aj_card_dark(fb, c);
        else aj_card(fb, c);
        const int tone = i == 0 ? 15 : 0, bg = i == 0 ? 0 : 15;
        aj_text_t(fb, c.x + 30, c.y + 26, AJ_PX_H1, k_names[i], true, tone, bg);
        int first;
        const int nc = subj_chapters(i, &first);
        char sub[64];
        if (have(i)) {
            int ne = 0;
            for (int k = 0; k < nc; k++) ne += s_chap[first + k].count;
            snprintf(sub, sizeof(sub), "%d 章 · %d 条", nc, ne);
            ajs_hit(c, ID_SUBJ0 + i);
        } else {
            snprintf(sub, sizeof(sub), "还没下载");
            any_missing = true;
        }
        aj_text_t(fb, c.x + 30, c.y + 94, AJ_PX_SMALL, sub, false, tone, bg);
        if (have(i)) aj_icon(fb, c.x + c.width - sh - 70, c.y + (c.height - sh - 40) / 2, AJ_ICON_CHEVRON, 40, i == 0 ? AJ_WHITE : AJ_INK, i == 0 ? AJ_INK : AJ_WHITE);
    }
    ajs_button(fb, (EpdRect){ AJ_MARGIN, y + 6, AJ_W - 2 * AJ_MARGIN, 110 }, "搜索标题", !any_missing, s_ent_n ? ID_SEARCH : ID_NONE);
    y += 136;
    if (any_missing) { ajs_button(fb, (EpdRect){ AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 110 }, "下载公式数据（约 40 KB）", true, ID_DL); y += 130; }
    aj_text_center_t(fb, AJ_W / 2, y + 10, AJ_PX_TINY, "AJie 整理 · CC BY 4.0 · 初中到高中常用公式", false, AJ_T_INK, 15);
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, y + 60, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);
}

static void render_chap(uint8_t* fb) {
    int first;
    const int n = subj_chapters(s_subj, &first);
    for (int k = 0; k < ROWS_PER_PAGE; k++) {
        const int i = s_page * ROWS_PER_PAGE + k;
        if (i >= n) break;
        char sub[24];
        snprintf(sub, sizeof(sub), "%d 条", s_chap[first + i].count);
        list_row(fb, k, s_chap[first + i].name, sub, false, ID_ROW0 + k);
    }
    pager(fb, n);
}

static void render_ents(uint8_t* fb) {
    const chap_t* c = &s_chap[s_cur_chap];
    ajs_font_t f;
    ajs_font_begin(&f);
    for (int k = 0; k < ROWS_PER_PAGE; k++) {
        const int i = s_page * ROWS_PER_PAGE + k;
        if (i >= c->count) break;
        const ent_t* e = &s_ent[c->first + i];
        // 第一行正文当副标题预览（去掉标记）。/ The first body line as a preview (markup kept raw).
        char sub[80] = "";
        if (e->body) {
            size_t l = strcspn(e->body, "\n");
            if (l > sizeof(sub) - 1) l = sizeof(sub) - 1;
            memcpy(sub, e->body, l);
            sub[l] = 0;
        }
        list_row(fb, k, e->title, sub[0] ? sub : NULL, true, ID_ROW0 + k);
    }
    ajs_font_end(&f);
    pager(fb, c->count);
}

static void render_entry(uint8_t* fb) {
    const ent_t* e = &s_ent[s_cur_ent];
    const chap_t* c = &s_chap[e->chap];
    const int sh = ajs_shade();
    EpdRect card = { AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, 830 };
    aj_card(fb, card);
    const int x = card.x + 28, w = card.width - sh - 56, bottom = card.y + card.height - sh - 20;
    char crumb[96];
    snprintf(crumb, sizeof(crumb), "%s · %s", k_names[c->subj], c->name);
    ajs_font_t f;
    ajs_font_begin(&f);
    aj_text_fit_t(fb, x, card.y + 22, w, AJ_PX_TINY, crumb, true, AJ_T_INK, 15);
    int y = aj_text_wrap_t(fb, x, card.y + 62, w, AJ_PX_H2, 52, e->title, 2, true, AJ_T_INK, 15);
    aj_fill(fb, (EpdRect){ x, y + 4, w, 3 }, AJ_INK);
    y += 30;
    s_body_more = false;
    const char* s = e->body ? e->body : "";
    char line[400];
    int idx = 0;
    while (*s) {
        size_t l = strcspn(s, "\n");
        const size_t m = l < sizeof(line) - 1 ? l : sizeof(line) - 1;
        memcpy(line, s, m);
        line[m] = 0;
        s += l + (s[l] == '\n');
        if (idx++ < s_body_skip) continue;
        // 先量再画，放不下就留到下一屏。/ Measure first; what does not fit waits for the next screen.
        const int ny = rich_line(fb, x, y + 8, w, BODY_PX, BODY_LH, line, false, 99);
        if (ny > bottom) { s_body_more = true; break; }
        rich_line(fb, x, y + 8, w, BODY_PX, BODY_LH, line, true, 99);
        y = ny;
        if (*s) ajs_dash_h(fb, x, y - 4, w, 3);
    }
    ajs_font_end(&f);
    if (s_body_more || s_body_skip) aj_text_right_t(fb, card.x + card.width - sh - 24, card.y + 22, AJ_PX_TINY, s_body_more ? "上滑看更多" : "下滑回前面", false, AJ_T_INK, 15);
    const int hw = (AJ_W - 2 * AJ_MARGIN - 18) / 2, by = card.y + card.height + 22;
    ajs_button(fb, (EpdRect){ AJ_MARGIN, by, hw, 104 }, "上一条", false, ID_PREV);
    ajs_button(fb, (EpdRect){ AJ_MARGIN + hw + 18, by, hw, 104 }, "下一条", true, ID_NEXT);
}

static const char k_keys[] = "qwertyuiopasdfghjklzxcvbnm";
#define KEYS 26
#define KEY_Y 700
#define KEY_H 92

static EpdRect key_rect(int k) {
    const int kw = (AJ_W - 2 * AJ_MARGIN - 9 * 8) / 10;
    const int row = k < 10 ? 0 : k < 19 ? 1 : 2;
    const int col = k < 10 ? k : k < 19 ? k - 10 : k - 19;
    const int x0 = AJ_MARGIN + (row ? (kw + 8) / 2 : 0);
    return (EpdRect){ x0 + col * (kw + 8), KEY_Y + row * (KEY_H + 10), kw, KEY_H };
}

static void do_search(void) {
    s_res_n = 0;
    if (!s_query[0]) return;
    for (int i = 0; i < s_ent_n && s_res_n < RESULTS; i++)
        if (read_pico_search_match(s_ent[i].title, s_query) || read_pico_search_match(s_chap[s_ent[i].chap].name, s_query)) s_res[s_res_n++] = i;
}

static void render_search(uint8_t* fb) {
    const int sh = ajs_shade();
    EpdRect in = { AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, 90 };
    aj_card(fb, in);
    char t[48];
    snprintf(t, sizeof(t), "%s_", s_query);
    aj_text_fit_t(fb, in.x + 24, in.y + (in.height - sh - 44) / 2 - 2, in.width - sh - 48, 44, s_query[0] ? t : "输入拼音或首字母，如 gg", s_query[0] != 0, AJ_T_INK, 15);
    int y = in.y + in.height + 14;
    ajs_font_t f;
    ajs_font_begin(&f);
    for (int k = 0; k < s_res_n; k++) {
        const ent_t* e = &s_ent[s_res[k]];
        EpdRect r = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 66 };
        aj_fill(fb, (EpdRect){ r.x, r.y + r.height - 2, r.width, 2 }, AJ_INK);
        char line[128];
        snprintf(line, sizeof(line), "%s  ·  %s %s", e->title, k_names[s_chap[e->chap].subj], s_chap[e->chap].name);
        aj_text_fit_t(fb, r.x + 8, r.y + 16, r.width - 16, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
        ajs_hit(r, ID_RES0 + k);
        y += 70;
    }
    ajs_font_end(&f);
    if (s_query[0] && !s_res_n) aj_text_center_t(fb, AJ_W / 2, y + 20, AJ_PX_SMALL, "没有找到", false, AJ_T_INK, 15);
    for (int k = 0; k < KEYS; k++) {
        EpdRect r = key_rect(k);
        aj_button(fb, r, "", false);
        char ch[2] = { k_keys[k], 0 };
        aj_text_center_t(fb, r.x + (r.width - sh) / 2, r.y + (r.height - sh - 40) / 2 - 4, 40, ch, true, AJ_T_INK, 15);
        ajs_hit(r, ID_KEY0 + k);
    }
    const int by = KEY_Y + 3 * (KEY_H + 10) + 6, hw = (AJ_W - 2 * AJ_MARGIN - 18) / 2;
    ajs_button(fb, (EpdRect){ AJ_MARGIN, by, hw, 100 }, "删除", false, ID_DEL);
    ajs_button(fb, (EpdRect){ AJ_MARGIN + hw + 18, by, hw, 100 }, "清空", false, ID_CLR);
}

static void formula_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    ajs_hits_reset();
    const char* title = "公式速查";
    char right[24] = "";
    switch (s_view) {
        case V_CHAP: title = k_names[s_subj]; break;
        case V_ENTS: title = s_chap[s_cur_chap].name; snprintf(right, sizeof(right), "%d 条", s_chap[s_cur_chap].count); break;
        case V_ENTRY: title = k_names[s_chap[s_ent[s_cur_ent].chap].subj]; break;
        case V_SEARCH: title = "搜索"; if (s_query[0]) snprintf(right, sizeof(right), "%d 条", s_res_n); break;
        case V_NO_WIFI: case V_DOWNLOAD: title = "下载公式"; break;
        default: break;
    }
    aj_header(fb, title, true, right[0] ? right : NULL);
    switch (s_view) {
        case V_SUBJ: render_subj(fb); break;
        case V_CHAP: render_chap(fb); break;
        case V_ENTS: render_ents(fb); break;
        case V_ENTRY: render_entry(fb); break;
        case V_SEARCH: render_search(fb); break;
        case V_NO_WIFI:
            ajs_center_note(fb, AJ_H / 2 - 220, AJ_ICON_WIFI, "还没有连过 Wi-Fi", "先在「传书」里选择网络并输入密码");
            ajs_button(fb, (EpdRect){ AJ_MARGIN, AJ_H / 2 + 60, AJ_W - 2 * AJ_MARGIN, 92 }, "去连接 Wi-Fi", true, ID_MAIN);
            break;
        case V_DOWNLOAD: ajs_dl_render(fb, "公式数据", ID_MAIN); break;
    }
}

/* ---- 动作 / Actions ---- */

static void open_entry(int i, view_t from) {
    s_cur_ent = i;
    s_body_skip = 0;
    s_from = from;
    s_view = V_ENTRY;
}

static app_redraw_t back(app_ctx_t* ctx) {
    switch (s_view) {
        case V_SUBJ: ctx->request_return = true; return APP_REDRAW_NONE;
        case V_ENTS: s_view = V_CHAP; s_page = 0; return APP_REDRAW_PAGE;
        case V_ENTRY:
            if (s_from == V_SEARCH) { s_view = V_SEARCH; return APP_REDRAW_PAGE; }
            s_cur_chap = s_ent[s_cur_ent].chap;
            s_page = (s_cur_ent - s_chap[s_cur_chap].first) / ROWS_PER_PAGE;
            s_view = V_ENTS;
            return APP_REDRAW_PAGE;
        case V_DOWNLOAD: ajs_dl_cancel(); return APP_REDRAW_PAGE;
        default: s_view = V_SUBJ; s_page = 0; return APP_REDRAW_PAGE;
    }
}

static app_redraw_t formula_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R && s_view != V_DOWNLOAD) return back(ctx);
    if (ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_D) {
        const int d = ev->type == UI_GESTURE_SWIPE_U ? 1 : -1;
        if (s_view == V_ENTRY) {
            if (d > 0 && !s_body_more) return APP_REDRAW_NONE;
            if (d < 0 && !s_body_skip) return APP_REDRAW_NONE;
            s_body_skip += d * 4;
            if (s_body_skip < 0) s_body_skip = 0;
            return APP_REDRAW_PAGE;
        }
        int total = 0, first;
        if (s_view == V_CHAP) total = subj_chapters(s_subj, &first);
        else if (s_view == V_ENTS) total = s_chap[s_cur_chap].count;
        else return APP_REDRAW_NONE;
        const int pages = (total + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE, p = s_page + d;
        if (p < 0 || p >= pages) return APP_REDRAW_NONE;
        s_page = p;
        return APP_REDRAW_PAGE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) return back(ctx);
    const int id = ajs_hit_tap(ev->x0, ev->y0, ev->x, ev->y);
    if (!id) return APP_REDRAW_NONE;
    switch (id) {
        case ID_SEARCH: s_view = V_SEARCH; do_search(); return APP_REDRAW_PAGE;
        case ID_DL: {
            static const char* const k_rel[] = { "formula/math.txt", "formula/physics.txt", "formula/chemistry.txt" };
            if (ajs_dl_begin(k_rel, SUBJECTS, 40, s_msg, sizeof(s_msg))) s_view = V_DOWNLOAD;
            return APP_REDRAW_PAGE;
        }
        case ID_MAIN:
            if (s_view == V_NO_WIFI) { app_transfer_open_wifi_setup(); ctx->request_app = &app_transfer; return APP_REDRAW_NONE; }
            if (s_view == V_DOWNLOAD && !ajs_dl_cancelling()) { ajs_dl_cancel(); return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        case ID_PREV: case ID_NEXT: {
            const int i = s_cur_ent + (id == ID_NEXT ? 1 : -1);
            if (i < 0 || i >= s_ent_n) return APP_REDRAW_NONE;
            open_entry(i, s_from);
            return APP_REDRAW_PAGE;
        }
        case ID_DEL: {
            const size_t n = strlen(s_query);
            if (!n) return APP_REDRAW_NONE;
            s_query[n - 1] = 0;
            do_search();
            return APP_REDRAW_PAGE;
        }
        case ID_CLR: if (!s_query[0]) return APP_REDRAW_NONE; s_query[0] = 0; do_search(); return APP_REDRAW_PAGE;
        default: break;
    }
    if (id >= ID_SUBJ0 && id < ID_SUBJ0 + SUBJECTS) { s_subj = id - ID_SUBJ0; s_page = 0; s_view = V_CHAP; return APP_REDRAW_PAGE; }
    if (id >= ID_ROW0 && id < ID_ROW0 + ROWS_PER_PAGE) {
        const int i = s_page * ROWS_PER_PAGE + id - ID_ROW0;
        if (s_view == V_CHAP) {
            int first;
            if (i >= subj_chapters(s_subj, &first)) return APP_REDRAW_NONE;
            s_cur_chap = first + i;
            s_page = 0;
            s_view = V_ENTS;
        } else if (s_view == V_ENTS) {
            if (i >= s_chap[s_cur_chap].count) return APP_REDRAW_NONE;
            open_entry(s_chap[s_cur_chap].first + i, V_ENTS);
        }
        return APP_REDRAW_PAGE;
    }
    if (id >= ID_KEY0 && id < ID_KEY0 + KEYS) {
        const size_t n = strlen(s_query);
        if (n + 1 >= sizeof(s_query)) return APP_REDRAW_NONE;
        s_query[n] = k_keys[id - ID_KEY0];
        s_query[n + 1] = 0;
        do_search();
        return APP_REDRAW_PAGE;
    }
    if (id >= ID_RES0 && id < ID_RES0 + s_res_n) { open_entry(s_res[id - ID_RES0], V_SEARCH); return APP_REDRAW_PAGE; }
    return APP_REDRAW_NONE;
}

static app_redraw_t formula_tick(app_ctx_t* ctx) {
    if (s_view != V_DOWNLOAD) return APP_REDRAW_NONE;
    const ajs_dl_state_t st = ajs_dl_poll(ctx->now_ms);
    if (st == AJS_DL_CONNECTING) return APP_REDRAW_NONE;
    if (st == AJS_DL_RUNNING) return ajs_dl_should_redraw(ctx->now_ms) && !(ctx->touch && ctx->touch->touched) ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
    if (st == AJS_DL_NO_WIFI) { s_view = V_NO_WIFI; return APP_REDRAW_PAGE; }
    snprintf(s_msg, sizeof(s_msg), "%s", ajs_dl_message(st));
    load();
    s_view = V_SUBJ;
    return APP_REDRAW_FULL;
}

/* ---- 生命周期 / Lifecycle ---- */

static void formula_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    ajs_hits_init();
    s_view = V_SUBJ;
    s_msg[0] = 0;
    s_query[0] = 0;
    s_res_n = 0;
    s_page = 0;
    load();
}

static void formula_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    ajs_dl_stop();
    unload();
    free(s_chap); free(s_ent);
    s_chap = NULL; s_ent = NULL;
    ajs_hits_free();
}

static void formula_media_lost(app_ctx_t* ctx) {
    (void)ctx;
    ajs_dl_stop();
    unload();
    s_view = V_SUBJ;
    snprintf(s_msg, sizeof(s_msg), "TF 卡不可用");
}

// 实体键：科目/章节/条目列表左右翻页；看公式时左 = 上一条，右 = 下一条，中 = 公式太长时往下翻；其余落到全局。
// 电源键（看公式）：单击 = 下一条，双击 = 上一条。
// Hardware keys: subject/chapter/entry lists page with left/right; viewing a formula: left = previous entry, right = next entry,
// middle = scroll down when long; the rest falls to global. Power key (viewing): click = next entry, double = previous.
static app_redraw_t formula_step_entry(int d) {
    const int i = s_cur_ent + d;
    if (i < 0 || i >= s_ent_n) return APP_REDRAW_NONE;
    open_entry(i, s_from);
    return APP_REDRAW_PAGE;
}
static app_redraw_t formula_key(app_ctx_t* ctx, int key) {
    if (s_view == V_ENTRY) {
        if (key == UI_KEY_1) return formula_step_entry(-1);
        if (key == UI_KEY_3) return formula_step_entry(1);
        if (key == UI_KEY_2) {
            ui_gesture_event_t ev = { .type = UI_GESTURE_SWIPE_U };
            return formula_gesture(ctx, &ev);
        }
        return APP_REDRAW_NONE;
    }
    if ((s_view == V_CHAP || s_view == V_ENTS) && (key == UI_KEY_1 || key == UI_KEY_3)) {
        ui_gesture_event_t ev = { .type = key == UI_KEY_1 ? UI_GESTURE_SWIPE_D : UI_GESTURE_SWIPE_U };
        return formula_gesture(ctx, &ev);
    }
    return APP_REDRAW_NONE;
}
static bool formula_pwant(void) { return ajie_prefs_pwr_turn() && s_view == V_ENTRY; }
static app_redraw_t formula_pclick(app_ctx_t* ctx, int dir) { (void)ctx; return formula_step_entry(dir > 0 ? 1 : -1); }

const app_desc_t app_ajie_formula = {
    .nav_keys = true,
    .on_key = formula_key,
    .wants_power_clicks = formula_pwant,
    .on_power_click = formula_pclick,
    .title = "公式速查 Formulas",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = formula_enter,
    .on_exit = formula_exit,
    .on_media_lost = formula_media_lost,
    .render = formula_render,
    .on_gesture = formula_gesture,
    .on_tick = formula_tick,
};
