/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 纸牌接龙（Klondike，一次翻一张）：左上牌堆点一下翻一张到废牌堆，翻完再点洗回；右上四个收牌区按花色从 A 收到 K；
 * 下面七列按红黑相间、点数递减叠放，空列只能放 K。
 * 操作只用点按：点一张明牌（及其下面的牌）选中，再点目标列 / 收牌区移过去；再点一次已选的牌 = 自动找去处（先收牌区）。
 * 黑白屏上红桃 / 方块画空心花色，黑桃 / 梅花画实心。可撤销一步，“自动收”把能收的全收上去。离页存当前用户 NVS（"ajsol"）。
 *
 * AJie solitaire (Klondike, draw one): tap the stock (top left) to turn one card onto the waste, tap the
 * empty stock to recycle; the four foundations (top right) build by suit from A to K; the seven tableau
 * columns build down in alternating colors, only a K goes to an empty column.
 * Taps only: tap a face-up card (and those under it) to select, then tap a target column / foundation; tapping
 * the selected card again finds a target by itself (foundations first). On the mono screen hearts and
 * diamonds are outlined, spades and clubs solid. One-step undo; "Auto" sends every playable card home.
 * Leaving stores the game in the current user's NVS ("ajsol").
 *
 * 冻结：点按在抬手时生效；render 只画图并记命中区。
 * Frozen: Taps act on release; render paints and records hit areas only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_ui.h"
#include "ajie_userdata.h"
#include "app.h"
#include "esp_random.h"
#include "nvs.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define NS "ajsol"
#define CW 84
#define CH 116
#define CGAP ((AJ_W - 2 * 18 - 7 * CW) / 6)
#define CX0 18
#define TOP_Y (AJ_BODY_TOP + 8)
#define TAB_Y (TOP_Y + CH + 26)
#define TAB_BOTTOM 1064
#define BTN_Y 1084
#define TABMAX 20
#define NONE 0xFF

typedef struct {
    uint8_t stock[24], waste[24], found[4], tab[7][TABMAX];
    uint8_t nstock, nwaste, ntab[7], ndown[7];
    uint16_t moves;
} sol_t;

static sol_t s_g, s_undo;
static bool s_undo_ok, s_loaded;
// 选中：来源（0..6 列，7 废牌堆，8..11 收牌区）与列里的起始位置。/ Selection: source and start index.
static int s_sel_src = -1, s_sel_idx;
static EpdRect s_btn[3];
static int s_cur;            // 按键光标：0 牌堆 1 废牌 2..5 收牌 6..12 列 / key cursor: stock, waste, foundations, columns
static bool s_cur_on;

static int suit(int c) { return c / 13; }
static int rank(int c) { return c % 13; }
static bool red(int c) { return suit(c) & 1; }

/* ---- 规则 / Rules ---- */

static void deal(void) {
    uint8_t d[52];
    for (int i = 0; i < 52; i++) d[i] = (uint8_t)i;
    for (int i = 51; i > 0; i--) {
        const int j = (int)(esp_random() % (uint32_t)(i + 1));
        const uint8_t t = d[i];
        d[i] = d[j];
        d[j] = t;
    }
    memset(&s_g, 0, sizeof(s_g));
    int k = 0;
    for (int c = 0; c < 7; c++) {
        for (int i = 0; i <= c; i++) s_g.tab[c][i] = d[k++];
        s_g.ntab[c] = (uint8_t)(c + 1);
        s_g.ndown[c] = (uint8_t)c;
    }
    while (k < 52) s_g.stock[s_g.nstock++] = d[k++];
    for (int f = 0; f < 4; f++) s_g.found[f] = 0;  // 收了几张 / cards home
    s_undo_ok = false;
    s_sel_src = -1;
}

static bool won(void) { return s_g.found[0] + s_g.found[1] + s_g.found[2] + s_g.found[3] == 52; }

static void snapshot(void) { s_undo = s_g; s_undo_ok = true; }

// 来源最上面那张（或列里第 idx 张）。/ Top card of a source (or card idx of a column).
static int src_card(int src, int idx) {
    if (src < 7) return idx < s_g.ntab[src] ? s_g.tab[src][idx] : -1;
    if (src == 7) return s_g.nwaste ? s_g.waste[s_g.nwaste - 1] : -1;
    const int f = src - 8;
    return s_g.found[f] ? f * 13 + s_g.found[f] - 1 : -1;
}

static int moving_count(int src, int idx) { return src < 7 ? s_g.ntab[src] - idx : 1; }

static bool can_found(int card, int f) { return suit(card) == f && rank(card) == s_g.found[f]; }

static bool can_tab(int card, int col) {
    if (!s_g.ntab[col]) return rank(card) == 12;
    const int top = s_g.tab[col][s_g.ntab[col] - 1];
    return s_g.ndown[col] < s_g.ntab[col] && red(top) != red(card) && rank(top) == rank(card) + 1;
}

static void flip_top(int col) {
    if (!s_g.ntab[col]) s_g.ndown[col] = 0;
    else if (s_g.ntab[col] && s_g.ndown[col] >= s_g.ntab[col]) s_g.ndown[col] = (uint8_t)(s_g.ntab[col] - 1);
}

static void remove_src(int src, int idx) {
    if (src < 7) {
        s_g.ntab[src] = (uint8_t)idx;
        flip_top(src);
    } else if (src == 7) s_g.nwaste--;
    else s_g.found[src - 8]--;
}

// 把选中的牌移到 dst（0..6 列，8..11 收牌区）。/ Move the selection to dst.
static bool try_move(int src, int idx, int dst) {
    if (src == dst) return false;
    const int card = src_card(src, idx), n = moving_count(src, idx);
    if (card < 0) return false;
    if (dst >= 8) {
        if (n != 1 || !can_found(card, dst - 8)) return false;
        snapshot();
        remove_src(src, idx);
        s_g.found[dst - 8]++;
    } else {
        if (!can_tab(card, dst) || s_g.ntab[dst] + n > TABMAX) return false;
        snapshot();
        uint8_t tmp[TABMAX];
        for (int i = 0; i < n; i++) tmp[i] = (uint8_t)(src < 7 ? s_g.tab[src][idx + i] : card);
        remove_src(src, idx);
        for (int i = 0; i < n; i++) s_g.tab[dst][s_g.ntab[dst]++] = tmp[i];
    }
    s_g.moves++;
    return true;
}

// 自动找去处：先收牌区，再别的列。/ Auto target: foundations first, then other columns.
static bool auto_move(int src, int idx) {
    for (int f = 0; f < 4; f++) if (try_move(src, idx, 8 + f)) return true;
    for (int c = 0; c < 7; c++) if (try_move(src, idx, c)) return true;
    return false;
}

static bool collect_all(void) {
    bool any = false, moved = true;
    while (moved) {
        moved = false;
        for (int s = 0; s <= 7 && !moved; s++) {
            const int idx = s < 7 ? s_g.ntab[s] - 1 : 0;
            if (s < 7 && idx < 0) continue;
            for (int f = 0; f < 4 && !moved; f++) {
                const sol_t keep = s_undo;
                const bool kept = s_undo_ok;
                if (try_move(s, idx, 8 + f)) {
                    if (any) { s_undo = keep; s_undo_ok = kept; }  // 一次“自动收”只占一步撤销 / One undo step for the batch
                    moved = any = true;
                }
            }
        }
    }
    return any;
}

static void draw_stock(void) {
    snapshot();
    if (s_g.nstock) s_g.waste[s_g.nwaste++] = s_g.stock[--s_g.nstock];
    else {
        while (s_g.nwaste) s_g.stock[s_g.nstock++] = s_g.waste[--s_g.nwaste];
    }
    s_g.moves++;
}

/* ---- 存档 / Save ---- */

static bool state_ok(void) {
    int seen[52] = { 0 }, n = 0;
    if (s_g.nstock > 24 || s_g.nwaste > 24) return false;
    for (int i = 0; i < s_g.nstock; i++) if (s_g.stock[i] < 52) { seen[s_g.stock[i]]++; n++; }
    for (int i = 0; i < s_g.nwaste; i++) if (s_g.waste[i] < 52) { seen[s_g.waste[i]]++; n++; }
    for (int f = 0; f < 4; f++) {
        if (s_g.found[f] > 13) return false;
        for (int r = 0; r < s_g.found[f]; r++) { seen[f * 13 + r]++; n++; }
    }
    for (int c = 0; c < 7; c++) {
        if (s_g.ntab[c] > TABMAX || (s_g.ntab[c] && s_g.ndown[c] >= s_g.ntab[c])) return false;
        for (int i = 0; i < s_g.ntab[c]; i++) if (s_g.tab[c][i] < 52) { seen[s_g.tab[c][i]]++; n++; }
    }
    if (n != 52) return false;
    for (int i = 0; i < 52; i++) if (seen[i] != 1) return false;
    return true;
}

static void sol_load(void) {
    s_loaded = true;
    nvs_handle_t h;
    bool ok = false;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(s_g);
        ok = nvs_get_blob(h, "game", &s_g, &n) == ESP_OK && n == sizeof(s_g) && state_ok();
        nvs_close(h);
    }
    if (!ok || won()) deal();
}

static void sol_save(void) {
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "game", &s_g, sizeof(s_g)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

/* ---- 绘制 / Drawing ---- */

static EpdRect col_rect(int c) { return (EpdRect){ CX0 + c * (CW + CGAP), TAB_Y, CW, CH }; }
static EpdRect top_rect(int slot) { return (EpdRect){ CX0 + slot * (CW + CGAP), TOP_Y, CW, CH }; }  // 0 牌堆 1 废牌 3..6 收牌 / 0 stock 1 waste 3..6 found

// 列里每张牌的纵向间距：牌多时压紧。/ Vertical fan steps; tighter when the column is long.
static void fan(int c, int* down, int* up) {
    *down = 18;
    *up = 46;
    const int nd = s_g.ndown[c] < s_g.ntab[c] ? s_g.ndown[c] : 0, nu = s_g.ntab[c] - nd;
    const int room = TAB_BOTTOM - TAB_Y - CH;
    if (nu > 1 && nd * *down + (nu - 1) * *up > room) *up = (room - nd * *down) / (nu - 1);
    if (*up < 26) *up = 26;
}

static int card_y(int c, int i) {
    int d, u;
    fan(c, &d, &u);
    const int nd = s_g.ndown[c];
    return TAB_Y + (i < nd ? i * d : nd * d + (i - nd) * u);
}

// 花色：隐式曲线逐行填。红色花色画空心。/ Suits from implicit shapes filled per row; red suits are outlined.
static bool suit_in(int s, float x, float y) {
    // x, y 在 [-1, 1]，y 向下。/ x, y in [-1, 1], y down.
    switch (s) {
    case 3: return (x < 0 ? -x : x) / 0.75f + (y < 0 ? -y : y) <= 1.0f;
    case 1: {
        const float X = x * 1.25f, Y = -(y * 1.25f) + 0.25f, a = X * X + Y * Y - 1.0f;
        return a * a * a - X * X * Y * Y * Y <= 0.0f;
    }
    case 0: {
        if (y > 0.45f && y < 1.0f && (x < 0 ? -x : x) < 0.12f + (y - 0.45f) * 0.6f) return true;
        const float X = x * 1.3f, Y = (y * 1.3f) + 0.35f, a = X * X + Y * Y - 1.0f;
        return a * a * a - X * X * Y * Y * Y <= 0.0f;
    }
    default: {
        if (y > 0.3f && y < 1.0f && (x < 0 ? -x : x) < 0.1f + (y - 0.3f) * 0.5f) return true;
        const float r = 0.36f;
        const float d1 = x * x + (y + 0.48f) * (y + 0.48f), d2 = (x - 0.44f) * (x - 0.44f) + (y - 0.1f) * (y - 0.1f),
                    d3 = (x + 0.44f) * (x + 0.44f) + (y - 0.1f) * (y - 0.1f);
        return d1 <= r * r || d2 <= r * r || d3 <= r * r;
    }
    }
}

static void draw_suit(uint8_t* fb, int s, int cx, int cy, int size) {
    const int h = size / 2;
    const bool outline = s & 1;
    for (int py = -h; py <= h; py++) {
        int run = 0;
        bool in = false;
        for (int px = -h; px <= h + 1; px++) {
            bool on = px <= h && suit_in(s, (float)px / h, (float)py / h);
            if (on && outline) {
                const float k = (float)h / (float)(h - 3);
                on = !suit_in(s, (float)px * k / h, (float)py * k / h);
            }
            if (on && !in) { run = px; in = true; }
            if (!on && in) {
                aj_fill(fb, (EpdRect){ cx + run, cy + py, px - run, 1 }, AJ_INK);
                in = false;
            }
        }
    }
}

static void draw_card(uint8_t* fb, EpdRect r, int card, bool face_up, bool sel, bool peek) {
    aj_fill(fb, r, AJ_INK);
    if (!face_up) {
        aj_fill(fb, (EpdRect){ r.x + 3, r.y + 3, r.width - 6, r.height - 6 }, AJ_WHITE);
        aj_hatch(fb, (EpdRect){ r.x + 8, r.y + 8, r.width - 16, r.height - 16 }, 10, 2);
        return;
    }
    if (!sel) aj_fill(fb, (EpdRect){ r.x + 3, r.y + 3, r.width - 6, r.height - 6 }, AJ_WHITE);
    static const char* const k_rank[13] = { "A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K" };
    const int ink = sel ? 15 : AJ_T_INK, bg = sel ? 0 : 15;
    aj_text_t(fb, r.x + 8, r.y + 4, AJ_PX_SMALL, k_rank[rank(card)], true, ink, bg);
    if (sel) {
        // 选中：反白，花色画在白方块里。/ Selected: inverted; the suit sits in a white box.
        aj_fill(fb, (EpdRect){ r.x + r.width - 38, r.y + 6, 32, 32 }, AJ_WHITE);
    }
    draw_suit(fb, suit(card), r.x + r.width - 22, r.y + 22, 24);
    if (!peek) {
        if (sel) aj_fill(fb, (EpdRect){ r.x + r.width / 2 - 28, r.y + r.height / 2 - 8, 56, 56 }, AJ_WHITE);
        draw_suit(fb, suit(card), r.x + r.width / 2, r.y + r.height / 2 + 20, 44);
    }
}

static void draw_slot(uint8_t* fb, EpdRect r, const char* label) {
    aj_round_stroke(fb, r, 0, 2, AJ_INK);
    if (label) aj_text_center_t(fb, r.x + r.width / 2, r.y + (r.height - AJ_PX_BODY) / 2 - 3, AJ_PX_BODY, label, true, AJ_T_INK, 15);
}

static void sol_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char note[24];
    snprintf(note, sizeof(note), "%u 步", (unsigned)s_g.moves);
    aj_header(fb, "纸牌接龙", true, note);
    // 牌堆与废牌。/ Stock and waste.
    if (s_g.nstock) draw_card(fb, top_rect(0), 0, false, false, false);
    else {
        const EpdRect r = top_rect(0);
        draw_slot(fb, r, NULL);
        aj_icon(fb, r.x + (r.width - 40) / 2, r.y + (r.height - 40) / 2, AJ_ICON_REFRESH, 40, AJ_INK, AJ_WHITE);
    }
    if (s_g.nwaste) draw_card(fb, top_rect(1), s_g.waste[s_g.nwaste - 1], true, s_sel_src == 7, false);
    else draw_slot(fb, top_rect(1), NULL);
    for (int f = 0; f < 4; f++) {
        const EpdRect r = top_rect(3 + f);
        if (s_g.found[f]) draw_card(fb, r, f * 13 + s_g.found[f] - 1, true, s_sel_src == 8 + f, false);
        else {
            draw_slot(fb, r, NULL);
            draw_suit(fb, f, r.x + r.width / 2, r.y + r.height / 2, 40);
        }
    }
    for (int c = 0; c < 7; c++) {
        if (!s_g.ntab[c]) { draw_slot(fb, col_rect(c), "K"); continue; }
        for (int i = 0; i < s_g.ntab[c]; i++) {
            EpdRect r = col_rect(c);
            r.y = card_y(c, i);
            const bool up = i >= s_g.ndown[c], last = i == s_g.ntab[c] - 1;
            draw_card(fb, r, s_g.tab[c][i], up, s_sel_src == c && i >= s_sel_idx, !last);
        }
    }
    if (s_cur_on && !won()) {
        EpdRect cr;
        if (s_cur == 0) cr = top_rect(0);
        else if (s_cur == 1) cr = top_rect(1);
        else if (s_cur < 6) cr = top_rect(3 + s_cur - 2);
        else {
            const int c = s_cur - 6;
            cr = col_rect(c);
            if (s_g.ntab[c]) cr.y = card_y(c, s_g.ntab[c] - 1);
        }
        // 光标：牌外一圈粗黑框，上方再加一条黑杠，叠在牌面上也看得清。/ Cursor: a thick black frame around the card plus a bar above it.
        aj_round_stroke(fb, (EpdRect){ cr.x - 5, cr.y - 5, cr.width + 10, cr.height + 10 }, 0, 4, AJ_INK);
        aj_fill(fb, (EpdRect){ cr.x - 5, cr.y - 14, cr.width + 10, 8 }, AJ_INK);
    }
    if (won()) {
        EpdRect w = { AJ_MARGIN + 40, 560, AJ_W - 2 * AJ_MARGIN - 80, 150 };
        aj_card_dark(fb, w);
        aj_text_center_t(fb, w.x + (w.width - 6) / 2, w.y + 30, AJ_PX_H1, "全部收完！", true, 15, 0);
        aj_text_center_t(fb, w.x + (w.width - 6) / 2, w.y + 96, AJ_PX_SMALL, note, false, 15, 0);
    }
    const int gap = 16, bw = (AJ_W - 2 * AJ_MARGIN - 2 * gap) / 3;
    static const char* const lbl[3] = { "新局", "撤销", "自动收" };
    for (int i = 0; i < 3; i++) {
        s_btn[i] = (EpdRect){ AJ_MARGIN + i * (bw + gap), BTN_Y, bw, 80 };
        aj_button(fb, s_btn[i], lbl[i], false);
    }
}

/* ---- 操作 / Actions ---- */

// 点到第几列的第几张（-1 = 空列的底位）。/ Which card of which column was hit (-1 = empty column slot).
static bool hit_tab(int x, int y, int* col, int* idx) {
    for (int c = 0; c < 7; c++) {
        const EpdRect r = col_rect(c);
        if (x < r.x || x >= r.x + r.width) continue;
        *col = c;
        if (!s_g.ntab[c]) { *idx = -1; return y >= r.y && y < r.y + CH; }
        for (int i = s_g.ntab[c] - 1; i >= 0; i--) {
            const int top = card_y(c, i), bot = i == s_g.ntab[c] - 1 ? top + CH : card_y(c, i + 1);
            if (y >= top && y < bot) { *idx = i; return true; }
        }
        return false;
    }
    return false;
}

static app_redraw_t target_action(int dst, int idx);

static app_redraw_t sol_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const int x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    if (ui_rect_hit(s_btn[0], x, y)) { deal(); return APP_REDRAW_FULL; }
    if (ui_rect_hit(s_btn[1], x, y)) {
        if (!s_undo_ok) return APP_REDRAW_NONE;
        s_g = s_undo;
        s_undo_ok = false;
        s_sel_src = -1;
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(s_btn[2], x, y)) { s_sel_src = -1; collect_all(); return APP_REDRAW_PAGE; }
    if (won()) return APP_REDRAW_NONE;
    // 点到的位置：dst 0..6 列 / 7 废牌 / 8..11 收牌区；idx 列内位置。/ Hit target and index.
    int dst = -1, idx = 0;
    if (ui_rect_hit(top_rect(0), x, y)) { s_sel_src = -1; draw_stock(); return APP_REDRAW_PAGE; }
    if (ui_rect_hit(top_rect(1), x, y)) dst = 7;
    for (int f = 0; f < 4; f++) if (ui_rect_hit(top_rect(3 + f), x, y)) dst = 8 + f;
    int col, ci;
    if (dst < 0 && hit_tab(x, y, &col, &ci)) { dst = col; idx = ci; }
    if (dst < 0) {
        if (s_sel_src < 0) return APP_REDRAW_NONE;
        s_sel_src = -1;
        return APP_REDRAW_PAGE;
    }
    return target_action(dst, idx);
}

// 选中 / 移动：dst 0..6 列、7 废牌、8..11 收牌区，idx 为列内位置。触摸与中键共用。
// Select or move: dst 0..6 column, 7 waste, 8..11 foundation; idx = index in the column. Shared by touch and the middle key.
static app_redraw_t target_action(int dst, int idx) {
    if (s_sel_src >= 0) {
        const int src = s_sel_src, sidx = s_sel_idx;
        s_sel_src = -1;
        // 再点已选的牌：自动找去处。/ Tapping the selection again: find a target.
        if (dst == src && (src >= 7 || idx >= sidx)) { auto_move(src, sidx); return APP_REDRAW_PAGE; }
        if (dst != 7 && try_move(src, sidx, dst)) return APP_REDRAW_PAGE;
        // 移不过去：改选新点的牌。/ Not movable: select the newly tapped card instead.
    }
    if (dst < 7) {
        if (idx < 0 || idx < s_g.ndown[dst]) return APP_REDRAW_PAGE;
        s_sel_src = dst;
        s_sel_idx = idx;
    } else if (src_card(dst, 0) >= 0) {
        s_sel_src = dst;
        s_sel_idx = 0;
    }
    return APP_REDRAW_PAGE;
}

// 左键 = 光标上一处，右键 = 下一处（牌堆→废牌→四个收牌位→七列，回绕），中键 = 点它：翻牌堆 / 选牌 / 把选中的牌放过去，
// 再点已选的牌自动找去处。赢了之后中键 = 新局。/ Left/right move the cursor (stock, waste, 4 foundations, 7 columns, wrapping);
// middle taps it: draw / select / drop the selection; tapping the selected card again finds a target. Restarts after a win.
static app_redraw_t sol_key(app_ctx_t* ctx, int key) {
    (void)ctx;
    if (key == UI_KEY_2) {
        if (won()) { deal(); return APP_REDRAW_FULL; }
        if (!s_cur_on) { s_cur_on = true; return APP_REDRAW_PAGE; }
        if (s_cur == 0) { s_sel_src = -1; draw_stock(); return APP_REDRAW_PAGE; }
        if (s_cur == 1) return target_action(7, 0);
        if (s_cur < 6) return target_action(8 + s_cur - 2, 0);
        const int c = s_cur - 6;
        return target_action(c, s_g.ntab[c] ? s_g.ntab[c] - 1 : -1);
    }
    if (key != UI_KEY_1 && key != UI_KEY_3) return APP_REDRAW_NONE;
    if (!s_cur_on) s_cur_on = true;
    else s_cur = (s_cur + (key == UI_KEY_3 ? 1 : 12)) % 13;
    return APP_REDRAW_PAGE;
}

static void sol_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_loaded) sol_load();
    s_sel_src = -1;
}

static void sol_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    sol_save();
}

const app_desc_t app_ajie_solitaire = {
    .title = "纸牌接龙 Solitaire",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .game_keys = true,
    .on_key = sol_key,
    .on_enter = sol_enter,
    .on_exit = sol_exit,
    .render = sol_render,
    .on_gesture = sol_gesture,
};
