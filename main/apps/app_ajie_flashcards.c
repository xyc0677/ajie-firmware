/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 卡片盒：自定义闪卡。卡组在传书网页「卡片盒」里新建、编辑正反面（支持中文），保存时以 *.cards.txt 走图书上传，
 * 进本页时搬进 /sdcard/words/cards/（.tsv，格式同背单词词书：正面\t\t背面\t备注）。复习直接用背单词引擎
 * （ajie_words.h）的 SM-2：“不认识/模糊/认识”，进度在 /sdcard/words/.ajw/cards/。本页只管界面标题与字段名。
 *
 * AJie flash cards: custom decks. Decks are created and edited (front and back, Chinese supported) in the transfer
 * page's "Cards" tab and uploaded as *.cards.txt through the book upload; entering this page moves them into
 * /sdcard/words/cards/ (.tsv in the word book format: front\t\tback\tnote). Reviews use the words engine's SM-2
 * (ajie_words.h) with Forgot/Unsure/Know; progress lives in /sdcard/words/.ajw/cards/. This page only owns the titles
 * and field names.
 *
 * 冻结：引擎是背单词共用的单例，离页关掉；每日统计与背单词合计；每次开始复习都给一组新卡（不受背单词今日新词数影响）。
 * Frozen: The engine is the shared words singleton and is closed on exit; daily stats are shared with words; each
 * session starts a fresh batch of new cards (not limited by today's word count).
 */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ajie_study.h"
#include "ajie_ui.h"
#include "ajie_words.h"
#include "app.h"
#include "esp_log.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

static const char* TAG = "ajie_cards";

#define DECK_SUB "cards"
#define DECK_DIR AJW_DIR "/" DECK_SUB
#define DECK_META AJW_DIR "/.ajw/" DECK_SUB
#define CUR_FILE DECK_DIR "/.current"
#define DECKS_MAX 24
#define DECKS_PER_PAGE 6

typedef enum { V_HOME, V_STUDY, V_DONE, V_DECKS } view_t;
enum { ID_NONE = 0, ID_DECK, ID_START, ID_FLIP, ID_FORGOT, ID_UNSURE, ID_KNOW, ID_HOME, ID_DECK0 = 100 };

typedef struct { char file[48]; char title[48]; } deck_t;

static view_t s_view;
static char s_msg[96];
static deck_t* s_decks;      ///< PSRAM
static int s_deck_n, s_deck_page;
static ajw_card_t* s_card;   ///< PSRAM
static bool s_flipped;
static int s_left;

#define CARD_Y (AJ_BODY_TOP + 10)
#define CARD_H 760
#define BTN_Y (CARD_Y + CARD_H + 24)
#define BTN_H 124

/* ---- 卡组 / Decks ---- */

static bool has_suffix(const char* s, const char* suf) {
    const size_t a = strlen(s), b = strlen(suf);
    return a > b && !strcasecmp(s + a - b, suf);
}

// 把传书网页上传的 *.cards.txt 搬进卡片盒。/ Move uploaded *.cards.txt files into the card box.
static int import_uploads(void) {
    DIR* d = opendir(AJW_UPLOAD_DIR);
    if (!d) return 0;
    char (*names)[64] = ajs_alloc(8 * sizeof(*names));
    int n = 0;
    struct dirent* e;
    while (names && n < 8 && (e = readdir(d)) != NULL)
        if (has_suffix(e->d_name, ".cards.txt") && strlen(e->d_name) < 60) snprintf(names[n++], sizeof(names[0]), "%.63s", e->d_name);
    closedir(d);
    int moved = 0;
    if (n) ajs_mkdirs(DECK_DIR);
    for (int i = 0; i < n; i++) {
        char from[160], to[160], stem[64];
        snprintf(stem, sizeof(stem), "%s", names[i]);
        stem[strlen(stem) - strlen(".cards.txt")] = 0;
        snprintf(from, sizeof(from), AJW_UPLOAD_DIR "/%s", names[i]);
        snprintf(to, sizeof(to), DECK_DIR "/%.40s.tsv", stem);
        remove(to);  // 同名重传就是更新卡组 / A re-upload replaces the deck
        if (rename(from, to) == 0) moved++;
        else ESP_LOGW(TAG, "move %s failed: %d", from, errno);
    }
    free(names);
    return moved;
}

static void read_title(const char* file, char* out, size_t n) {
    snprintf(out, n, "%s", file);
    char* dot = strrchr(out, '.');
    if (dot) *dot = 0;
    char path[160];
    snprintf(path, sizeof(path), DECK_DIR "/%s", file);
    FILE* f = fopen(path, "rb");
    if (!f) return;
    char line[160];
    for (int i = 0; i < 6 && fgets(line, sizeof(line), f); i++) {
        char* p = line;
        if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
        if (p[0] != '#') break;
        if (!strncasecmp(p, "# title:", 8)) {
            p += 8;
            while (*p == ' ') p++;
            p[strcspn(p, "\r\n")] = 0;
            if (*p) snprintf(out, n, "%s", p);
            break;
        }
    }
    fclose(f);
}

static void refresh_decks(void) {
    s_deck_n = 0;
    if (!s_decks) return;
    DIR* d = opendir(DECK_DIR);
    if (!d) return;
    struct dirent* e;
    while (s_deck_n < DECKS_MAX && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= 48 || !has_suffix(e->d_name, ".tsv")) continue;
        snprintf(s_decks[s_deck_n++].file, sizeof(s_decks[0].file), "%.47s", e->d_name);
    }
    closedir(d);
    for (int i = 1; i < s_deck_n; i++)
        for (int j = i; j > 0 && strcmp(s_decks[j - 1].file, s_decks[j].file) > 0; j--) {
            deck_t t = s_decks[j]; s_decks[j] = s_decks[j - 1]; s_decks[j - 1] = t;
        }
    for (int i = 0; i < s_deck_n; i++) read_title(s_decks[i].file, s_decks[i].title, sizeof(s_decks[i].title));
}

static bool open_deck(const char* file) {
    char rel[64];
    snprintf(rel, sizeof(rel), DECK_SUB "/%s", file);
    ajs_mkdirs(DECK_META);  // 引擎只建 .ajw，子目录要自己建 / The engine creates .ajw only
    return ajw_open(rel);
}

static void save_current(const char* file) {
    FILE* f = fopen(CUR_FILE, "wb");
    if (f) { fputs(file, f); fclose(f); }
}

static void open_current(void) {
    refresh_decks();
    char cur[48] = "";
    FILE* f = fopen(CUR_FILE, "rb");
    if (f) {
        if (fgets(cur, sizeof(cur), f)) cur[strcspn(cur, "\r\n")] = 0;
        fclose(f);
    }
    if (cur[0] && open_deck(cur)) return;
    for (int i = 0; i < s_deck_n; i++)
        if (open_deck(s_decks[i].file)) { save_current(s_decks[i].file); return; }
}

static const char* deck_file(void) {
    const char* f = ajw_file();
    return !strncmp(f, DECK_SUB "/", sizeof(DECK_SUB)) ? f + sizeof(DECK_SUB) : f;
}

static int new_batch(void) {
    const int left = ajw_new_left(), n = ajw_new_per_day();
    return left < n ? left : n;
}

/* ---- 绘制 / Drawing ---- */

static void render_home(uint8_t* fb) {
    if (!ajw_is_open()) {
        ajs_center_note(fb, 330, AJ_ICON_WIDGETS, "还没有卡组", "在传书网页「卡片盒」里新建卡组");
        aj_text_center_t(fb, AJ_W / 2, 560, AJ_PX_SMALL, "保存后回到这里就能复习", false, AJ_T_INK, 15);
        if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, 640, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);
        return;
    }
    const int sh = ajs_shade();
    EpdRect b = { AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, 200 };
    aj_card_dark(fb, b);
    ajs_hit(b, ID_DECK);
    const int x = b.x + 28, xr = b.x + b.width - sh - 28;
    aj_text_right_t(fb, xr, b.y + 34, AJ_PX_TINY, "换卡组", true, 15, 0);
    aj_text_fit_t(fb, x, b.y + 26, xr - 110 - x, AJ_PX_H2, ajw_title(), true, 15, 0);
    char line[96];
    snprintf(line, sizeof(line), "已学 %d / %d 张 · 熟记 %d", ajw_seen_count(), ajw_count(), ajw_mature_count());
    aj_text_t(fb, x, b.y + 88, AJ_PX_SMALL, line, false, 15, 0);
    ajs_meter(fb, (EpdRect){ x, b.y + 140, xr - x, 22 }, ajw_seen_count(), ajw_count(), true);

    EpdRect t = { AJ_MARGIN, b.y + b.height + 22, AJ_W - 2 * AJ_MARGIN, 200 };
    aj_card(fb, t);
    const int cw = (t.width - sh) / 2;
    char v[2][16];
    snprintf(v[0], sizeof(v[0]), "%d", ajw_due_count());
    snprintf(v[1], sizeof(v[1]), "%d", new_batch());
    static const char* const k_lab[2] = { "待复习", "新卡" };
    for (int i = 0; i < 2; i++) {
        const int cx = t.x + cw * i + cw / 2;
        if (i) aj_fill(fb, (EpdRect){ t.x + cw, t.y + 28, 2, t.height - sh - 56 }, AJ_INK);
        aj_text_center_t(fb, cx, t.y + 26, AJ_PX_TINY, k_lab[i], true, AJ_T_INK, 15);
        aj_text_center_t(fb, cx, t.y + 70, 72, v[i], true, AJ_T_INK, 15);
    }
    const int plan = ajw_due_count() + new_batch();
    char go[48];
    if (plan > 0) snprintf(go, sizeof(go), "开始复习 · %d 张", plan);
    else snprintf(go, sizeof(go), "这个卡组都复习完了");
    const int gy = t.y + t.height + 24;
    ajs_button(fb, (EpdRect){ AJ_MARGIN, gy, AJ_W - 2 * AJ_MARGIN, 120 }, go, true, plan > 0 ? ID_START : ID_NONE);
    // 每组新卡数沿用背单词的“新词数”设置（共用引擎），这里不另设。/ The batch size follows the words "new per day" setting.
    aj_text_center_t(fb, AJ_W / 2, gy + 160, AJ_PX_TINY, "在传书网页「卡片盒」里编辑卡片 · SM-2 间隔重复", false, AJ_T_INK, 15);
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, gy + 220, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);
}

static void render_study(uint8_t* fb) {
    const int sh = ajs_shade();
    EpdRect c = { AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, CARD_H };
    aj_card(fb, c);
    ajs_hit(c, ID_FLIP);
    const int x = c.x + 32, w = c.width - sh - 64;
    ajs_font_t f;
    ajs_font_begin(&f);
    if (!s_flipped) {
        ajs_tag(fb, c.x + 24, c.y + 24, ajw_session_current_is_new() ? "新卡" : "复习", false);
        // 正面居中，按长度挑字号。/ The front is centered; size picked by length.
        const int len = ajs_u8_count(s_card->word);
        const int px = len <= 6 ? 88 : len <= 12 ? 64 : 48;
        const int lines = (aj_text_w(px, s_card->word, true) + w - 1) / w;
        const int y = c.y + (c.height - sh) / 2 - (lines * (px + 18)) / 2 - 20;
        if (lines <= 1) aj_text_center_t(fb, c.x + (c.width - sh) / 2, y, px, s_card->word, true, AJ_T_INK, 15);
        else aj_text_wrap_t(fb, x, y, w, px, px + 18, s_card->word, 4, true, AJ_T_INK, 15);
        ajs_font_end(&f);
        aj_text_center_t(fb, c.x + (c.width - sh) / 2, c.y + c.height - sh - 70, AJ_PX_TINY, "点卡片看背面", false, AJ_T_INK, 15);
        ajs_button(fb, (EpdRect){ AJ_MARGIN, BTN_Y, AJ_W - 2 * AJ_MARGIN, BTN_H }, "看背面", true, ID_FLIP);
        return;
    }
    int y = aj_text_wrap_t(fb, x, c.y + 28, w, AJ_PX_H2, 54, s_card->word, 2, true, AJ_T_INK, 15);
    aj_fill(fb, (EpdRect){ x, y + 6, w, 3 }, AJ_INK);
    y += 32;
    const int bottom = c.y + c.height - sh - 24;
    y = aj_text_wrap_t(fb, x, y, w, AJ_PX_BODY + 4, 52, s_card->mean[0] ? s_card->mean : "（背面是空的）", s_card->note[0] ? 8 : 11,
                       false, AJ_T_INK, 15);
    if (s_card->note[0] && y + 60 < bottom) {
        y += 16;
        ajs_tag(fb, x, y, "备注", false);
        y += 56;
        const int lines = (bottom - y) / 40;
        if (lines > 0) aj_text_wrap_t(fb, x, y, w, AJ_PX_SMALL, 40, s_card->note, lines > 5 ? 5 : lines, false, AJ_T_INK, 15);
    }
    ajs_font_end(&f);
    const int gap = 16, bw = (AJ_W - 2 * AJ_MARGIN - 2 * gap) / 3;
    ajs_button(fb, (EpdRect){ AJ_MARGIN, BTN_Y, bw, BTN_H }, "不认识", false, ID_FORGOT);
    ajs_button(fb, (EpdRect){ AJ_MARGIN + bw + gap, BTN_Y, bw, BTN_H }, "模糊", false, ID_UNSURE);
    ajs_button(fb, (EpdRect){ AJ_MARGIN + 2 * (bw + gap), BTN_Y, bw, BTN_H }, "认识", true, ID_KNOW);
}

static void render_done(uint8_t* fb) {
    ajs_center_note(fb, 300, AJ_ICON_CHECK, "这组复习完了", NULL);
    char line[64];
    snprintf(line, sizeof(line), "本组 %d 张", ajw_session_done());
    aj_text_center_t(fb, AJ_W / 2, 470, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
    int y = 600;
    if (ajw_due_count() + new_batch() > 0) { ajs_button(fb, (EpdRect){ AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 110 }, "再来一组", true, ID_START); y += 134; }
    ajs_button(fb, (EpdRect){ AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 110 }, "返回", false, ID_HOME);
}

static void render_decks(uint8_t* fb) {
    if (!s_deck_n) ajs_center_note(fb, 330, AJ_ICON_WIDGETS, "还没有卡组", "在传书网页「卡片盒」里新建");
    const int sh = ajs_shade();
    for (int k = 0; k < DECKS_PER_PAGE; k++) {
        const int i = s_deck_page * DECKS_PER_PAGE + k;
        if (i >= s_deck_n) break;
        EpdRect c = { AJ_MARGIN, CARD_Y + k * 136, AJ_W - 2 * AJ_MARGIN, 120 };
        aj_card(fb, c);
        ajs_hit(c, ID_DECK0 + i);
        const int x = c.x + 26, xr = c.x + c.width - sh - 24;
        const bool cur = ajw_is_open() && !strcmp(deck_file(), s_decks[i].file);
        if (cur) ajs_tag(fb, xr - aj_text_w(AJ_PX_TINY, "使用中", true) - 24, c.y + 20, "使用中", false);
        aj_text_fit_t(fb, x, c.y + 18, xr - 150 - x, AJ_PX_BODY + 4, s_decks[i].title, true, AJ_T_INK, 15);
        aj_text_fit_t(fb, x, c.y + 70, xr - x, AJ_PX_TINY, s_decks[i].file, false, AJ_T_INK, 15);
    }
    const int pages = (s_deck_n + DECKS_PER_PAGE - 1) / DECKS_PER_PAGE;
    if (pages > 1) aj_dots(fb, AJ_W / 2, AJ_H - 70, pages, s_deck_page);
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, CARD_Y + DECKS_PER_PAGE * 136 + 10, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);
}

static void cards_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    ajs_hits_reset();
    char right[24] = "";
    const char* title = "卡片盒";
    if (s_view == V_STUDY) { title = s_flipped ? "背面" : "正面"; snprintf(right, sizeof(right), "剩 %d", ajw_session_left()); }
    if (s_view == V_DECKS) { title = "卡组"; snprintf(right, sizeof(right), "%d 个", s_deck_n); }
    aj_header(fb, title, true, right[0] ? right : NULL);
    switch (s_view) {
        case V_HOME: render_home(fb); break;
        case V_STUDY: render_study(fb); break;
        case V_DONE: render_done(fb); break;
        case V_DECKS: render_decks(fb); break;
    }
}

/* ---- 动作 / Actions ---- */

static void next_card(void) {
    const int idx = ajw_session_current();
    s_flipped = false;
    if (idx < 0) { s_view = V_DONE; return; }
    if (!s_card || !ajw_read(idx, s_card)) {
        if (s_card) { memset(s_card, 0, sizeof(*s_card)); snprintf(s_card->word, sizeof(s_card->word), "?"); }
    }
}

static void start(void) {
    s_msg[0] = 0;
    // 每次都给一组新卡：卡片盒的新卡不跟背单词抢今日名额。/ Always a fresh batch: cards do not share the words' daily quota.
    s_left = ajw_session_start(true);
    if (!s_left) { snprintf(s_msg, sizeof(s_msg), "没有要复习的卡片"); s_view = V_HOME; return; }
    s_view = V_STUDY;
    next_card();
}

static app_redraw_t back(app_ctx_t* ctx) {
    if (s_view == V_HOME) { ctx->request_return = true; return APP_REDRAW_NONE; }
    s_view = V_HOME;
    s_msg[0] = 0;
    return APP_REDRAW_PAGE;
}

static app_redraw_t cards_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_R) return back(ctx);
    if (s_view == V_DECKS && (ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_D)) {
        const int pages = (s_deck_n + DECKS_PER_PAGE - 1) / DECKS_PER_PAGE;
        const int p = s_deck_page + (ev->type == UI_GESTURE_SWIPE_U ? 1 : -1);
        if (p < 0 || p >= pages) return APP_REDRAW_NONE;
        s_deck_page = p;
        return APP_REDRAW_PAGE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) return back(ctx);
    const int id = ajs_hit_tap(ev->x0, ev->y0, ev->x, ev->y);
    switch (id) {
        case ID_NONE: return APP_REDRAW_NONE;
        case ID_DECK: refresh_decks(); s_msg[0] = 0; s_deck_page = 0; s_view = V_DECKS; return APP_REDRAW_PAGE;
        case ID_START: start(); return APP_REDRAW_PAGE;
        case ID_HOME: s_view = V_HOME; return APP_REDRAW_PAGE;
        case ID_FLIP: if (s_flipped) return APP_REDRAW_NONE; s_flipped = true; return APP_REDRAW_PAGE;
        case ID_FORGOT: case ID_UNSURE: case ID_KNOW:
            ajw_session_answer(id == ID_KNOW ? AJW_KNOW : id == ID_UNSURE ? AJW_UNSURE : AJW_FORGOT);
            next_card();
            return APP_REDRAW_PAGE;
        default: break;
    }
    if (id >= ID_DECK0 && id < ID_DECK0 + s_deck_n) {
        const char* file = s_decks[id - ID_DECK0].file;
        if (open_deck(file)) { save_current(file); s_view = V_HOME; s_msg[0] = 0; }
        else { snprintf(s_msg, sizeof(s_msg), "打不开这个卡组"); open_current(); }
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

/* ---- 生命周期 / Lifecycle ---- */

static void cards_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    ajs_hits_init();
    s_view = V_HOME;
    s_msg[0] = 0;
    s_card = ajs_alloc(sizeof(ajw_card_t));
    if (s_card) memset(s_card, 0, sizeof(*s_card));
    s_decks = ajs_alloc(DECKS_MAX * sizeof(deck_t));
    ajs_mkdirs(DECK_DIR);
    const int moved = import_uploads();
    open_current();
    if (moved > 0) snprintf(s_msg, sizeof(s_msg), "收到 %d 个上传的卡组", moved);
}

static void cards_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    ajw_close();
    free(s_card); free(s_decks);
    s_card = NULL; s_decks = NULL;
    s_deck_n = 0;
    ajs_hits_free();
}

static void cards_media_lost(app_ctx_t* ctx) {
    (void)ctx;
    ajw_close();
    s_deck_n = 0;
    s_view = V_HOME;
    snprintf(s_msg, sizeof(s_msg), "TF 卡不可用");
}

// 实体键：学习中翻面后 左 = 忘了，中 = 认识，右 = 模糊；未翻面时中 = 翻面；主页中 = 开始；卡组页左右翻页；其余落到全局。
// 电源键：学习中单击 = 翻面 / 认识，双击 = 忘了。
// Hardware keys: while studying, once flipped left = forgot, middle = know, right = unsure; unflipped middle = flip; home middle
// = start; the deck list pages with left/right; anything else falls to the global keys. Power key: click = flip / know, double = forgot.
static app_redraw_t answer_card(int a) {
    ajw_session_answer(a);
    next_card();
    return APP_REDRAW_PAGE;
}
static app_redraw_t cards_key(app_ctx_t* ctx, int key) {
    if (s_view == V_STUDY) {
        if (!s_flipped) {
            if (key == UI_KEY_2) { s_flipped = true; return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        }
        return key == UI_KEY_1 ? answer_card(AJW_FORGOT) : key == UI_KEY_2 ? answer_card(AJW_KNOW)
             : key == UI_KEY_3 ? answer_card(AJW_UNSURE) : APP_REDRAW_NONE;
    }
    if (s_view == V_HOME && key == UI_KEY_2) { start(); return APP_REDRAW_PAGE; }
    if (s_view == V_DONE && key == UI_KEY_2) { s_view = V_HOME; return APP_REDRAW_PAGE; }
    if (s_view == V_DECKS && (key == UI_KEY_1 || key == UI_KEY_3)) {
        ui_gesture_event_t ev = { .type = key == UI_KEY_1 ? UI_GESTURE_SWIPE_D : UI_GESTURE_SWIPE_U };
        return cards_gesture(ctx, &ev);
    }
    return APP_REDRAW_NONE;
}
static bool cards_pwant(void) { return ajie_prefs_pwr_turn() && s_view == V_STUDY; }
static app_redraw_t cards_pclick(app_ctx_t* ctx, int dir) {
    (void)ctx;
    if (dir > 0) {
        if (!s_flipped) { s_flipped = true; return APP_REDRAW_PAGE; }
        return answer_card(AJW_KNOW);
    }
    return s_flipped ? answer_card(AJW_FORGOT) : APP_REDRAW_NONE;
}

const app_desc_t app_ajie_flashcards = {
    .nav_keys = true,
    .on_key = cards_key,
    .wants_power_clicks = cards_pwant,
    .on_power_click = cards_pclick,
    .title = "卡片盒 Cards",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = cards_enter,
    .on_exit = cards_exit,
    .on_media_lost = cards_media_lost,
    .render = cards_render,
    .on_gesture = cards_gesture,
};
