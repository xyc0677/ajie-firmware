/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie “订阅”页：一键更新 RSS 订阅（每源一本 EPUB 进书架“订阅”文件夹）、稍后读队列、每日一篇、
 * 微信读书笔记（同步与按书浏览）、手机扫码打开传书网页管理订阅。网络和成书在 ajie_subs 的后台任务里，
 * 本页只连网、发起任务、读状态画图（结构同同步与书源页）。当天还没更新且开了自动更新时，进页自动联网更新。
 *
 * AJie "Subscriptions" page: one-tap RSS update (one EPUB per feed into the shelf's 订阅 folder), the
 * read-later queue, the daily article, WeRead notes (sync and per-book browsing) and a QR code that opens the
 * transfer page on the phone to manage feeds. Networking and book making run in ajie_subs's background task;
 * this page only connects, starts jobs, reads the status and paints (same structure as the sync page).
 * Entering the page connects and updates automatically when auto update is on and today is not done yet.
 *
 * 冻结：离页取消任务并关闭网络；只用方块扁平风格、纯黑白。
 * Frozen: leaving the page cancels work and stops networking; blocks style, black and white only.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_httpx.h"
#include "ajie_session.h"
#include "ajie_subs.h"
#include "ajie_ui.h"
#include "ajie_widgets.h"
#include "ajie_wrnotes.h"
#include "app.h"
#include "app_transfer.h"
#include "book_store.h"
#include "esp_heap_caps.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ui_wifi_qr.h"
#include "weread.h"

#define HIT_MAX 16
#define PER_PAGE 9
#define ROW_H AJ_ROW_H
#define NOTE_PX AJ_PX_SMALL
#define NOTE_LH 44
#define NOTE_TOP (AJ_BODY_TOP + 16)
#define NOTE_ROWS ((AJ_H - 100 - NOTE_TOP) / NOTE_LH)

typedef enum { V_HOME, V_FEEDS, V_LATER, V_NOTES, V_NOTE, V_DAILY, V_QR, V_NO_WIFI, V_CONNECT, V_RUN, V_RESULT } view_t;
typedef enum { NEXT_NONE = 0, NEXT_RUN, NEXT_QR } next_t;

typedef struct {
    uint32_t off;
    uint16_t len;
    uint8_t kind;  ///< 0 正文 1 标题 2 引用 3 空行 / 0 body, 1 heading, 2 quote, 3 blank
} row_t;

static view_t s_view, s_back;
static EpdRect s_hit[HIT_MAX];
static int s_hit_n;
static bool s_net, s_ready;
static next_t s_next;
static int s_jobs;
static char s_msg[120];
static char s_ssid[33];
static char s_url[64];
static int s_page;
static bool s_open_daily;
static bool s_was_running;
static int64_t s_last_paint;
// PSRAM
static aj_subs_cfg_t* s_cfg;
static char (*s_names)[AJ_WRNOTES_NAME];
static int s_name_n;
static char* s_text;
static row_t* s_rows;
static int s_row_n;
static char s_note_title[AJ_WRNOTES_NAME];


static void hit(EpdRect r) { if (s_hit_n < HIT_MAX) s_hit[s_hit_n++] = r; }

static int hit_at(uint16_t x, uint16_t y) {
    for (int i = 0; i < s_hit_n; i++) if (ui_rect_hit(s_hit[i], x, y)) return i;
    return -1;
}

static const char* err_text(esp_err_t err) {
    switch (err) {
        case ESP_ERR_INVALID_STATE: return "已取消";
        case ESP_ERR_NO_MEM: return "内存不足";
        case ESP_ERR_NOT_FOUND: return "没有找到存储卡";
        case ESP_ERR_INVALID_RESPONSE: return "服务器返回了错误";
        default: return "网络连接失败，请稍后重试";
    }
}

static void free_note(void) {
    free(s_text); s_text = NULL;
    free(s_rows); s_rows = NULL;
    s_row_n = 0;
}

/* ---- 笔记排版 / Note layout ---- */

static void layout_note(void) {
    s_row_n = 0;
    if (!s_text) return;
    const size_t len = strlen(s_text);
    int cap = 512;
    s_rows = heap_caps_malloc(sizeof(row_t) * (size_t)cap, MALLOC_CAP_SPIRAM);
    if (!s_rows) return;
    char ch[5];
    for (size_t p = 0; p < len;) {
        size_t e = p;
        while (e < len && s_text[e] != '\n') e++;
        size_t s = p;
        uint8_t kind = 0;
        if (e - s >= 2 && s_text[s] == '#') { kind = 1; while (s < e && (s_text[s] == '#' || s_text[s] == ' ')) s++; }
        else if (e - s >= 2 && s_text[s] == '>' && s_text[s + 1] == ' ') { kind = 2; s += 2; }
        else if (e == s) kind = 3;
        const int width = AJ_W - 2 * AJ_MARGIN - (kind == 2 ? 28 : 0);
        const bool bold = kind == 1;
        do {
            if (s_row_n == cap) {
                cap *= 2;
                row_t* nr = realloc(s_rows, sizeof(row_t) * (size_t)cap);  // 大块 malloc 自动进 PSRAM / Large blocks land in PSRAM
                if (!nr) return;
                s_rows = nr;
            }
            size_t r = s;
            int w = 0;
            while (r < e) {
                size_t n = 1;
                unsigned char c = (unsigned char)s_text[r];
                if (c >= 0xF0) n = 4; else if (c >= 0xE0) n = 3; else if (c >= 0xC0) n = 2;
                if (r + n > e) n = e - r;
                memcpy(ch, s_text + r, n);
                ch[n] = 0;
                int cw = aj_text_w(NOTE_PX, ch, bold);
                // 行首不放标点（避头点）：这类标点允许挤在行尾。/ No punctuation at line start: let it hang at the end.
                static const char* const k_close[] = { "，", "。", "、", "；", "：", "！", "？", "）", "」", "』", "》", "”", NULL };
                bool hang = false;
                for (int k = 0; k_close[k] && !hang; k++) hang = !strcmp(ch, k_close[k]);
                if (w + cw > width && r > s && !(hang && w + cw <= width + NOTE_PX)) break;
                w += cw;
                r += n;
                if (r - s > 60000) break;
            }
            s_rows[s_row_n++] = (row_t){ .off = (uint32_t)s, .len = (uint16_t)(r - s), .kind = kind };
            s = r;
        } while (s < e);
        p = e + 1;
    }
}

/* ---- 网络 / Network ---- */

static void go_run(int jobs) {
    s_jobs = jobs;
    if (!s_ready) {
        s_next = NEXT_RUN;
        if (!s_net) {
            aj_net_state_t st = ajie_session_begin_web();  // 订阅页要扫码设置 / The feeds page is set up by QR
            if (st == AJ_NET_NO_WIFI) { s_next = NEXT_NONE; s_view = V_NO_WIFI; return; }
            if (st == AJ_NET_FAILED) { s_next = NEXT_NONE; ajie_session_end(); s_view = V_RESULT; s_back = V_HOME; snprintf(s_msg, sizeof(s_msg), "无法启动 Wi-Fi，请重试"); return; }
            s_net = true;
        }
        s_view = V_CONNECT;
        return;
    }
    esp_err_t err = ajie_subs_start(jobs);
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) { s_view = V_RUN; s_was_running = true; }
    else { s_view = V_RESULT; s_back = V_HOME; snprintf(s_msg, sizeof(s_msg), "%s", err_text(err)); }
}

static void go_qr(void) {
    if (s_ready) { s_view = V_QR; return; }
    s_next = NEXT_QR;
    if (!s_net) {
        aj_net_state_t st = ajie_session_begin_web();  // 订阅页要扫码设置 / The feeds page is set up by QR
        if (st == AJ_NET_NO_WIFI) { s_next = NEXT_NONE; s_view = V_NO_WIFI; return; }
        if (st == AJ_NET_FAILED) { s_next = NEXT_NONE; ajie_session_end(); s_view = V_RESULT; s_back = V_HOME; snprintf(s_msg, sizeof(s_msg), "无法启动 Wi-Fi，请重试"); return; }
        s_net = true;
    }
    s_view = V_CONNECT;
}

static void on_ready(void) {
    read_pico_transfer_status_t st = {0};
    read_pico_transfer_get_status(&st);
    snprintf(s_url, sizeof(s_url), "%s", st.url);
    if (s_url[0]) ui_wifi_qr_prepare_url(s_url);
    next_t n = s_next;
    s_next = NEXT_NONE;
    if (n == NEXT_RUN) go_run(s_jobs);
    else if (n == NEXT_QR) s_view = V_QR;
    else if (ajie_subs_busy()) { s_view = V_RUN; s_was_running = true; }
}

/* ---- 绘制 / Drawing ---- */

static void center_note(uint8_t* fb, aj_icon_t icon, const char* title, const char* sub) {
    const int cy = AJ_H / 2 - 200;
    aj_icon(fb, (AJ_W - 64) / 2, cy, icon, 64, AJ_INK, AJ_WHITE);
    int y = aj_text_wrap_t(fb, AJ_MARGIN, cy + 96, AJ_W - 2 * AJ_MARGIN, AJ_PX_H2, AJ_PX_H2 + 12, title, 3, true, AJ_T_INK, 15);
    if (sub) aj_text_wrap_t(fb, AJ_MARGIN, y + 20, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10, sub, 4, false, AJ_T_INK, 15);
}

static EpdRect pill(uint8_t* fb, int y, const char* label, bool primary) {
    EpdRect r = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 88 };
    aj_button(fb, r, label, primary);
    hit(r);
    return r;
}

static int row(uint8_t* fb, int y, aj_icon_t icon, const char* label, const char* value, bool chevron) {
    EpdRect r;
    y = aj_list_row(fb, y, icon, label, value, chevron, false, &r);
    hit(r);
    return y;
}

static void day_text(uint32_t day, char* out, size_t cap) {
    if (!day) snprintf(out, cap, "还没有更新过");
    else snprintf(out, cap, "上次更新 %u 月 %u 日", (unsigned)(day / 100 % 100), (unsigned)(day % 100));
}

static void render_home(uint8_t* fb) {
    aj_subs_status_t st;
    ajie_subs_status(&st);
    int y = AJ_BODY_TOP + 28;
    pill(fb, y, st.running ? "正在更新…" : "立即更新", true);  // 0
    char t[80], v[48];
    day_text(st.last_day, t, sizeof(t));
    aj_text_center_t(fb, AJ_W / 2, y + 108, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    y += 160;
    y = aj_section(fb, y, "内容");
    snprintf(v, sizeof(v), "%d 个", ajie_subs_feed_count());
    y = row(fb, y, AJ_ICON_LIBRARY, "订阅源", ajie_subs_feed_count() ? v : "未添加", true);  // 1
    int lp = ajie_later_pending();
    snprintf(v, sizeof(v), "%d 篇待抓取", lp);
    y = row(fb, y, AJ_ICON_TRANSFER, "稍后读", lp ? v : NULL, true);  // 2
    y = row(fb, y, AJ_ICON_WEREAD, "微信读书笔记", NULL, true);  // 3
    const aj_daily_t* d = ajie_daily_get();
    y = row(fb, y, AJ_ICON_CALENDAR, "每日一篇", d->valid ? NULL : "未生成", true);  // 4
    y = aj_section(fb, y, "管理");
    y = row(fb, y, AJ_ICON_QRCODE, "手机扫码管理订阅", NULL, true);  // 5
    EpdRect r;
    int ny = aj_list_row(fb, y, AJ_ICON_CLOCK, "每天自动更新", NULL, false, true, &r);
    aj_switch(fb, AJ_W - AJ_MARGIN, y + ROW_H / 2, ajie_subs_auto());
    hit(r);  // 6
    aj_text_wrap_t(fb, AJ_MARGIN, ny + 28, AJ_W - 2 * AJ_MARGIN, AJ_PX_TINY, AJ_PX_TINY + 10,
                   "每天第一次联网时自动更新；每个源一期一本，放在书架「订阅」里", 2, false, AJ_T_INK, 15);
}

static void render_feeds(uint8_t* fb) {
    if (!s_cfg || !s_cfg->count) {
        center_note(fb, AJ_ICON_LIBRARY, "还没有订阅源", "在传书网页的「订阅」页添加 RSS / Atom 地址，有预设可选");
        pill(fb, AJ_H - 200, "手机扫码添加", true);
        return;
    }
    int y = AJ_BODY_TOP;
    for (int i = 0; i < s_cfg->count && i < PER_PAGE + 1; i++) {
        const aj_sub_feed_t* f = &s_cfg->feeds[i];
        char sub[96], host[48];
        ajx_host(f->url, host, sizeof(host));
        snprintf(sub, sizeof(sub), "%s · 每期 %u 篇%s%s", host, f->max, f->full ? " · 全文" : "", f->img ? " · 插图" : "");
        aj_text_fit_t(fb, AJ_MARGIN, y + 12, AJ_W - 2 * AJ_MARGIN, AJ_PX_BODY, f->name, true, AJ_T_INK, 15);
        aj_text_fit_t(fb, AJ_MARGIN, y + 56, AJ_W - 2 * AJ_MARGIN, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
        aj_hline(fb, AJ_MARGIN, y + 94, AJ_W - 2 * AJ_MARGIN, AJ_INK);
        y += 96;
    }
    pill(fb, AJ_H - 200, "手机扫码增删订阅源", false);
}

static void render_later(uint8_t* fb) {
    int n = ajie_later_pending();
    char t[64];
    snprintf(t, sizeof(t), n ? "%d 篇等待抓取" : "队列是空的", n);
    center_note(fb, AJ_ICON_TRANSFER, t, "在手机上打开传书网页「订阅」页，粘贴网址或文字。网址在联网时抓取正文，存进书架「稍后读」");
    if (n) pill(fb, AJ_H - 312, "立即抓取", true);
    else hit((EpdRect){ 0, 0, 0, 0 });
    pill(fb, AJ_H - 200, "手机扫码打开网页", !n);
}

static void render_notes(uint8_t* fb) {
    const bool logged = weread_logged_in();
    int y = AJ_BODY_TOP + 20;
    pill(fb, y, logged ? "同步微信读书笔记" : "先在「微信读书」里扫码登录", logged);  // 0
    y += 110;
    if (!s_name_n) {
        aj_text_wrap_t(fb, AJ_MARGIN, y + 60, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10,
                       "同步后每本书的划线和想法会存成 Markdown，可在这里按书浏览，也能在传书网页下载", 4, false, AJ_T_INK, 15);
        return;
    }
    const int per = 8;
    int pages = (s_name_n + per - 1) / per;
    if (s_page >= pages) s_page = pages - 1;
    for (int k = 0; k < per; k++) {
        int i = s_page * per + k;
        if (i >= s_name_n) break;
        EpdRect r;
        y = aj_list_row(fb, y, AJ_ICON_COUNT, s_names[i], NULL, true, false, &r);
        hit(r);  // 1..
    }
    char t[32];
    snprintf(t, sizeof(t), "%d / %d", s_page + 1, pages);
    aj_text_center_t(fb, AJ_W / 2, AJ_H - 70, AJ_PX_TINY, t, false, AJ_T_INK, 15);
}

static void render_note(uint8_t* fb) {
    if (!s_rows || !s_row_n) { center_note(fb, AJ_ICON_INFO, "这本书还没有笔记", NULL); return; }
    int pages = (s_row_n + NOTE_ROWS - 1) / NOTE_ROWS;
    if (s_page >= pages) s_page = pages - 1;
    char* line = malloc(65536);
    if (!line) return;
    for (int k = 0; k < NOTE_ROWS; k++) {
        int i = s_page * NOTE_ROWS + k;
        if (i >= s_row_n) break;
        const row_t* r = &s_rows[i];
        int y = NOTE_TOP + k * NOTE_LH;
        if (r->kind == 3) continue;
        memcpy(line, s_text + r->off, r->len);
        line[r->len] = 0;
        int x = AJ_MARGIN;
        if (r->kind == 2) { aj_fill(fb, (EpdRect){ AJ_MARGIN, y + 2, 6, NOTE_LH - 4 }, AJ_INK); x += 28; }
        aj_text_t(fb, x, y + 6, NOTE_PX, line, r->kind == 1, AJ_T_INK, 15);
    }
    free(line);
    char t[32];
    snprintf(t, sizeof(t), "%d / %d", s_page + 1, pages);
    aj_text_center_t(fb, AJ_W / 2, AJ_H - 70, AJ_PX_TINY, t, false, AJ_T_INK, 15);
}

static void render_daily(uint8_t* fb) {
    const aj_daily_t* d = ajie_daily_get();
    if (!d->valid) {
        center_note(fb, AJ_ICON_CALENDAR, "还没有每日一篇", "添加订阅源并更新后，每天从当天的新文章里挑一篇放在这里");
        EpdRect card = { AJ_MARGIN, AJ_H - 380, AJ_W - 2 * AJ_MARGIN, 260 };
        aj_card(fb, card);
        aj_text_t(fb, card.x + 28, card.y + 22, AJ_PX_TINY, "今日诗词", false, AJ_T_INK, 15);
        aj_w_poem(fb, (EpdRect){ card.x + 28, card.y + 66, card.width - 56, card.height - 80 }, AJ_WHITE);
        return;
    }
    int y = AJ_BODY_TOP + 24;
    char t[96];
    snprintf(t, sizeof(t), "%s · %u 月 %u 日", d->source, (unsigned)(d->day / 100 % 100), (unsigned)(d->day % 100));
    aj_text_t(fb, AJ_MARGIN, y, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    y = aj_text_wrap_t(fb, AJ_MARGIN, y + 44, AJ_W - 2 * AJ_MARGIN, AJ_PX_H2, AJ_PX_H2 + 14, d->title, 3, true, AJ_T_INK, 15);
    aj_rule_deco(fb, AJ_MARGIN, y + 14, AJ_W - 2 * AJ_MARGIN);
    aj_text_wrap_t(fb, AJ_MARGIN, y + 44, AJ_W - 2 * AJ_MARGIN, AJ_PX_BODY, AJ_PX_BODY + 22, d->excerpt, 11, false, AJ_T_INK, 15);
    pill(fb, AJ_H - 200, "阅读全文", true);
}

static void render_qr(uint8_t* fb) {
    if (!s_url[0]) { center_note(fb, AJ_ICON_WIFI, "没有拿到设备地址", "请返回后重试"); return; }
    const int size = 420;
    EpdRect q = { (AJ_W - size) / 2, AJ_BODY_TOP + 60, size, size };
    aj_card(fb, (EpdRect){ q.x - 20, q.y - 20, q.width + 40, q.height + 40 });
    ui_wifi_qr_draw(fb, q);
    int y = q.y + q.height + 60;
    aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_H2, s_url, true, AJ_T_INK, 15);
    aj_text_wrap_t(fb, AJ_MARGIN, y + 80, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10,
                   "手机连同一个 Wi-Fi，扫码打开传书网页，在「订阅」页添加订阅源、推送稍后读、下载读书笔记", 4, false, AJ_T_INK, 15);
}

static void render_run(uint8_t* fb) {
    aj_subs_status_t st;
    ajie_subs_status(&st);
    int y = AJ_BODY_TOP + 140;
    aj_icon(fb, (AJ_W - 64) / 2, y, AJ_ICON_REFRESH, 64, AJ_INK, AJ_WHITE);
    const char* what = (st.job & AJ_JOB_NOTES) ? "正在同步笔记" : (st.job & AJ_JOB_FEEDS) ? "正在更新订阅" : "正在抓取稍后读";
    aj_text_center_t(fb, AJ_W / 2, y + 100, AJ_PX_H2, what, true, AJ_T_INK, 15);
    y = aj_text_wrap_t(fb, AJ_MARGIN, y + 170, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10, st.msg, 3, false, AJ_T_INK, 15);
    if (st.total) aj_progress(fb, (EpdRect){ AJ_MARGIN + 40, y + 40, AJ_W - 2 * AJ_MARGIN - 80, 12 }, st.done * 100 / st.total, AJ_INK);
    char t[64];
    snprintf(t, sizeof(t), "新文章 %d 篇 · 生成 %d 本", st.articles, st.books);
    aj_text_center_t(fb, AJ_W / 2, y + 90, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    pill(fb, AJ_H - 200, "取消", false);
}

static const char* view_title(void) {
    switch (s_view) {
        case V_FEEDS: return "订阅源";
        case V_LATER: return "稍后读";
        case V_NOTES: return "读书笔记";
        case V_NOTE: return s_note_title;
        case V_DAILY: return "每日一篇";
        case V_QR: return "手机管理";
        default: return "订阅";
    }
}

static void subs_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    s_hit_n = 0;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char title[AJ_WRNOTES_NAME];
    snprintf(title, sizeof(title), "%s", view_title());
    size_t n = strlen(title);
    while (n > 0 && aj_text_w(AJ_PX_H1, title, true) > AJ_W - 2 * AJ_MARGIN - 120) {
        do n--; while (n > 0 && ((unsigned char)title[n] & 0xC0) == 0x80);
        title[n] = 0;
    }
    aj_header(fb, title, true, NULL);
    switch (s_view) {
        case V_HOME: render_home(fb); break;
        case V_FEEDS: render_feeds(fb); break;
        case V_LATER: render_later(fb); break;
        case V_NOTES: render_notes(fb); break;
        case V_NOTE: render_note(fb); break;
        case V_DAILY: render_daily(fb); break;
        case V_QR: render_qr(fb); break;
        case V_NO_WIFI:
            center_note(fb, AJ_ICON_WIFI, "还没有连过 Wi-Fi", "先在「传书」里选择网络并输入密码");
            pill(fb, AJ_H / 2 + 120, "去连接 Wi-Fi", true);
            break;
        case V_CONNECT: {
            char t[64];
            snprintf(t, sizeof(t), "正在连接 %s", s_ssid);
            center_note(fb, AJ_ICON_WIFI, t, NULL);
            break;
        }
        case V_RUN: render_run(fb); break;
        case V_RESULT:
            center_note(fb, AJ_ICON_INFO, s_msg, NULL);
            pill(fb, AJ_H / 2 + 160, "好", true);
            break;
    }
}

/* ---- 生命周期 / Lifecycle ---- */

static void load_cfg(void) {
    if (!s_cfg) s_cfg = heap_caps_malloc(sizeof(*s_cfg), MALLOC_CAP_SPIRAM);
    if (s_cfg) ajie_subs_load(s_cfg);
}

static void load_names(void) {
    if (!s_names) s_names = heap_caps_malloc(AJ_WRNOTES_MAX * AJ_WRNOTES_NAME, MALLOC_CAP_SPIRAM);
    s_name_n = s_names ? ajie_wrnotes_list(s_names, AJ_WRNOTES_MAX) : 0;
}

static void subs_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    ajie_subs_init();
    s_net = s_ready = false;
    s_next = NEXT_NONE;
    s_url[0] = s_msg[0] = 0;
    s_page = 0;
    s_was_running = false;
    bool configured = false;
    read_pico_transfer_get_saved_wifi(s_ssid, &configured);
    load_cfg();
    s_view = V_HOME;
    if (s_open_daily) { s_open_daily = false; s_view = V_DAILY; }
    else if (ajie_subs_busy()) { s_view = V_RUN; s_was_running = true; }
    else if (ajie_subs_due() && configured) go_run(AJ_JOB_FEEDS | AJ_JOB_LATER);
}

static void subs_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    if (s_net) ajie_session_end();  // 会通知 ajie_subs 取消并等待 / Notifies ajie_subs to cancel and wait
    else ajie_subs_cancel_wait(4000);
    s_net = s_ready = false;
    ui_wifi_qr_clear();
    if (ajie_subs_take_changed()) book_store_notify_changed();
    free_note();
    free(s_cfg); s_cfg = NULL;
    free(s_names); s_names = NULL;
    s_name_n = 0;
}

// TF 卡拔了：先停后台任务，免得往没挂载的卡上写。/ Card removed: stop the worker before it writes to a missing card.
static void subs_media_lost(app_ctx_t* ctx) {
    (void)ctx;
    ajie_subs_cancel_wait(4000);
    free_note();
}

static app_redraw_t subs_tick(app_ctx_t* ctx) {
    if (s_net && !s_ready) {
        aj_net_state_t st = ajie_session_poll();
        if (st == AJ_NET_READY) {
            s_ready = true;
            on_ready();
            return APP_REDRAW_PAGE;
        }
        if (st == AJ_NET_FAILED) {
            ajie_session_end();
            s_net = false;
            s_next = NEXT_NONE;
            s_view = V_RESULT;
            s_back = V_HOME;
            snprintf(s_msg, sizeof(s_msg), "连不上 Wi-Fi，请检查网络后重试");
            return APP_REDRAW_PAGE;
        }
    } else if (s_net) ajie_session_poll();
    if (s_view == V_RUN) {
        aj_subs_status_t st;
        ajie_subs_status(&st);
        if (!st.running && s_was_running) {
            s_was_running = false;
            if (ajie_subs_take_changed()) book_store_notify_changed();
            if (st.err == ESP_OK) {
                if (st.job & AJ_JOB_NOTES) snprintf(s_msg, sizeof(s_msg), "笔记已同步，更新了 %d 本", st.books);
                else if (st.job & AJ_JOB_FEEDS)
                    snprintf(s_msg, sizeof(s_msg), st.articles ? "更新完成：%d 本新刊，共 %d 篇" : "更新完成，没有新文章", st.books, st.articles);
                else snprintf(s_msg, sizeof(s_msg), "已存进书架「稍后读」%d 篇", st.books);
                if (st.failed) {
                    size_t n = strlen(s_msg);
                    snprintf(s_msg + n, sizeof(s_msg) - n, "（%d 项失败）", st.failed);
                }
            } else if (st.err == ESP_ERR_INVALID_STATE && (st.job & AJ_JOB_NOTES)) snprintf(s_msg, sizeof(s_msg), "微信读书登录已失效，请重新扫码");
            else snprintf(s_msg, sizeof(s_msg), "%s", err_text(st.err));
            s_back = (st.job & AJ_JOB_NOTES) ? V_NOTES : V_HOME;
            if (s_back == V_NOTES) load_names();
            s_view = V_RESULT;
            return APP_REDRAW_PAGE;
        }
        // 进度两秒刷一次，墨水屏别刷太勤。/ Repaint progress every two seconds; e-ink should not flash too often.
        if (ctx->now_ms - s_last_paint > 2000 && !(ctx->touch && ctx->touch->touched)) {
            s_last_paint = ctx->now_ms;
            return APP_REDRAW_PAGE;
        }
    }
    return APP_REDRAW_NONE;
}

static void open_note(int i) {
    free_note();
    snprintf(s_note_title, sizeof(s_note_title), "%s", s_names[i]);
    size_t len = 0;
    if (ajie_wrnotes_read(s_names[i], &s_text, &len)) layout_note();
    s_page = 0;
    s_view = V_NOTE;
}

static app_redraw_t back(app_ctx_t* ctx) {
    switch (s_view) {
        case V_NOTE: free_note(); s_view = V_NOTES; s_page = 0; return APP_REDRAW_PAGE;
        case V_FEEDS: case V_LATER: case V_NOTES: case V_DAILY: case V_QR: case V_NO_WIFI:
            s_view = V_HOME; s_page = 0; return APP_REDRAW_PAGE;
        case V_RESULT: s_view = s_back; return APP_REDRAW_PAGE;
        case V_RUN: case V_CONNECT: return APP_REDRAW_NONE;
        default: ctx->request_return = true; return APP_REDRAW_NONE;
    }
}

static app_redraw_t page_turn(int dir) {
    int total = s_view == V_NOTE ? (s_row_n + NOTE_ROWS - 1) / NOTE_ROWS : (s_name_n + 7) / 8;
    int np = s_page + dir;
    if (np < 0 || np >= total) return APP_REDRAW_NONE;
    s_page = np;
    return APP_REDRAW_PAGE;
}

static app_redraw_t subs_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if ((s_view == V_NOTE || s_view == V_NOTES) && (ev->type == UI_GESTURE_SWIPE_L || ev->type == UI_GESTURE_SWIPE_R))
        return page_turn(ev->type == UI_GESTURE_SWIPE_L ? 1 : -1);
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const uint16_t x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) return back(ctx);
    int b = hit_at(x, y);
    switch (s_view) {
        case V_HOME:
            if (b == 0) {
                if (!ajie_subs_feed_count() && !ajie_later_pending()) { s_view = V_FEEDS; return APP_REDRAW_PAGE; }
                go_run(AJ_JOB_FEEDS | AJ_JOB_LATER);
            } else if (b == 1) { load_cfg(); s_view = V_FEEDS; }
            else if (b == 2) s_view = V_LATER;
            else if (b == 3) { load_names(); s_page = 0; s_view = V_NOTES; }
            else if (b == 4) s_view = V_DAILY;
            else if (b == 5) go_qr();
            else if (b == 6) ajie_subs_set_auto(!ajie_subs_auto());
            else return APP_REDRAW_NONE;
            return APP_REDRAW_PAGE;
        case V_FEEDS:
            if (b == 0) { go_qr(); return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        case V_LATER:
            if (b == 0 && ajie_later_pending()) { go_run(AJ_JOB_LATER); return APP_REDRAW_PAGE; }
            if (b == 1) { go_qr(); return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        case V_NOTES:
            if (b == 0) {
                if (!weread_logged_in()) { ctx->request_app = &app_ajie_weread; return APP_REDRAW_NONE; }
                go_run(AJ_JOB_NOTES);
                return APP_REDRAW_PAGE;
            }
            if (b >= 1) {
                int i = s_page * 8 + b - 1;
                if (i < s_name_n) { open_note(i); return APP_REDRAW_PAGE; }
            }
            return APP_REDRAW_NONE;
        case V_NOTE:
            // 点左半边上一页、右半边下一页。/ Tap the left half for the previous page, the right half for the next.
            return page_turn(x < AJ_W / 2 ? -1 : 1);
        case V_DAILY:
            if (b == 0 && ajie_daily_get()->valid) {
                app_book_open_direct(AJ_DAILY_PATH);
                ctx->request_app = &app_book;
            }
            return APP_REDRAW_NONE;
        case V_NO_WIFI:
            if (b == 0) { app_transfer_open_wifi_setup(); ctx->request_app = &app_transfer; }
            return APP_REDRAW_NONE;
        case V_RUN:
            if (b == 0) ajie_subs_cancel();
            return APP_REDRAW_NONE;
        case V_RESULT:
            if (b == 0) { s_view = s_back; return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        default: return APP_REDRAW_NONE;
    }
}

/* ---- 首页组件 / Home widget ---- */

void ajie_subs_draw_daily_widget(uint8_t* fb, EpdRect r) {
    const aj_daily_t* d = ajie_daily_get();
    aj_text_t(fb, r.x, r.y, AJ_PX_TINY, "每日一篇", false, AJ_T_INK, 15);
    if (!d->valid) {
        aj_text_wrap_t(fb, r.x, r.y + 48, r.width, AJ_PX_SMALL, AJ_PX_SMALL + 10, "添加订阅源后，每天从新文章里挑一篇", 2, false, AJ_T_INK, 15);
        return;
    }
    char t[80];
    snprintf(t, sizeof(t), "%s · %u/%u", d->source, (unsigned)(d->day / 100 % 100), (unsigned)(d->day % 100));
    aj_text_right_t(fb, r.x + r.width, r.y, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    int y = aj_text_wrap_t(fb, r.x, r.y + 44, r.width, AJ_PX_BODY, AJ_PX_BODY + 10, d->title, 2, true, AJ_T_INK, 15);
    int lines = (r.y + r.height - y - 8) / (AJ_PX_TINY + 10);
    if (lines > 0) aj_text_wrap_t(fb, r.x, y + 8, r.width, AJ_PX_TINY, AJ_PX_TINY + 10, d->excerpt, lines, false, AJ_T_INK, 15);
}

AJ_NAV_KEYS(subs, subs_gesture)
AJ_NAV_POWER(subs, subs_gesture, (s_view == V_NOTE || s_view == V_NOTES))

const app_desc_t app_ajie_subs = {
    .nav_keys = true,
    .on_key = subs_key,
    .wants_power_clicks = subs_pwant,
    .on_power_click = subs_pclick,
    .title = "订阅 Feeds",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = subs_enter,
    .on_exit = subs_exit,
    .on_media_lost = subs_media_lost,
    .render = subs_render,
    .on_gesture = subs_gesture,
    .on_tick = subs_tick,
};

// 首页“每日一篇”组件点进来直接看今天这篇。/ Tapping the home "daily article" widget opens today's article directly.
static void daily_enter(app_ctx_t* ctx) {
    s_open_daily = true;
    subs_enter(ctx);
}

const app_desc_t app_ajie_daily = {
    .title = "每日一篇 Daily",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = daily_enter,
    .on_exit = subs_exit,
    .on_media_lost = subs_media_lost,
    .render = subs_render,
    .on_gesture = subs_gesture,
    .on_tick = subs_tick,
};
