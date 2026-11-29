/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 微信读书：用已保存的 Wi-Fi 联网，首次进入先看风险说明，扫码登录后显示云端书架（封面网格），
 * 点一本看详情，可整本下载成 EPUB 放进本机书架，并在云端和本机之间同步进度。
 * 网络都在工作任务里做，主循环只画图和读状态。
 *
 * AJie WeRead: joins the saved Wi-Fi, shows a risk notice on first use, logs in by QR, shows
 * the cloud shelf as a cover grid; a book's detail page can cache it as EPUB into the local
 * shelf and sync progress both ways. Networking runs in a worker task; the loop only paints.
 *
 * 冻结：只在用户点按时联网下载；离页时取消任务并关闭网络。
 * Frozen: Download only on user taps; leaving the page cancels work and stops networking.
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "ajie_common.h"
#include "ajie_prefs.h"
#include "ajie_session.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_transfer.h"
#include "book_image.h"
#include "book_progress.h"
#include "book_store.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "read_pico_sd.h"
#include "read_pico_transfer.h"
#include "settings.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ui_wifi_qr.h"
#include "weread.h"

static const char* TAG = "ajie_wr";

#define WR_MAX 60
#define COVER_BYTES (AJ_COVER_W * AJ_COVER_H)
#define CACHE_DIR "/sdcard/.ajie/weread"
#define COLS 3
#define PER_PAGE 9
#define CW 168
#define CH 235

typedef enum { V_NO_WIFI, V_CONNECTING, V_NOTICE, V_LOGIN, V_LOADING, V_SHELF, V_DETAIL, V_DOWNLOAD, V_ERROR } view_t;
typedef enum { CMD_SHELF = 1, CMD_LOGIN, CMD_CACHE, CMD_PULL, CMD_PUSH } cmd_t;

static view_t s_view;
static weread_book_t* s_books;
static uint8_t* s_covers;
static uint8_t s_cover_ok[WR_MAX];  // 0 未取，1 有图，2 失败 / 0 not yet, 1 image, 2 failed
static int s_count;
static int s_page, s_sel;
static char s_msg[160];
static char s_qr_url[200];
static volatile bool s_qr_new;
static volatile int s_done, s_total;
static volatile bool s_dirty, s_cancel, s_quit;
static char s_local[BOOK_STORE_PATH_MAX];
static int s_partial;      // 断点续传已缓存章节数 / chapters cached for resume
static int64_t s_poll_us;  // 上次驱动传书服务重连 / last transfer service poll
static bool s_net_pending, s_net_started, s_net_ready;
static char s_ssid[33];
static TaskHandle_t s_task;
static QueueHandle_t s_queue;
static SemaphoreHandle_t s_lock;
static EpdRect s_btn[4];
static int s_btn_n;

static void lock(void) { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_lock); }

static void set_view(view_t v, const char* msg) {
    lock();
    s_view = v;
    if (msg) snprintf(s_msg, sizeof(s_msg), "%s", msg);
    s_dirty = true;
    unlock();
}

/* ---- 本机缓存索引 / Local cache index ---- */

static void index_path(const char* book_id, char* out, size_t n) {
    snprintf(out, n, CACHE_DIR "/%s.path", book_id);
}

static bool local_copy(const char* book_id, char* out, size_t n) {
    char p[96];
    index_path(book_id, p, sizeof(p));
    FILE* f = fopen(p, "r");
    if (!f) return false;
    bool ok = fgets(out, (int)n, f) != NULL;
    fclose(f);
    if (!ok) return false;
    out[strcspn(out, "\r\n")] = 0;
    struct stat st;
    return out[0] && stat(out, &st) == 0;
}

static void ensure_dirs(void) {
    mkdir("/sdcard/.ajie", 0775);
    mkdir(CACHE_DIR, 0775);
}

/* ---- 工作任务 / Worker ---- */

static void fetch_covers(void) {
    ensure_dirs();
    for (int i = 0; i < s_count && !s_quit; i++) {
        if (uxQueueMessagesWaiting(s_queue)) return;  // 有新命令就先让路。/ Yield to a new command.
        if (s_cover_ok[i]) continue;
        char path[96];
        snprintf(path, sizeof(path), CACHE_DIR "/%s.g8", s_books[i].book_id);
        uint8_t* dst = s_covers + (size_t)i * COVER_BYTES;
        FILE* f = fopen(path, "rb");
        if (f) {
            bool ok = fread(dst, COVER_BYTES, 1, f) == 1;
            fclose(f);
            if (ok) { s_cover_ok[i] = 1; s_dirty = true; continue; }
        }
        uint8_t* data = NULL;
        size_t len = 0;
        s_cover_ok[i] = 2;
        if (s_books[i].cover_url[0] && weread_download(s_books[i].cover_url, &data, &len, 1024 * 1024) == ESP_OK) {
            uint8_t* px = NULL;
            uint16_t w = 0, h = 0;
            if (book_image_decode(data, len, 648u * 1000u, &px, &w, &h) && px) {
                ajie_cover_fit(px, w, h, dst);
                free(px);
                s_cover_ok[i] = 1;
                f = fopen(path, "wb");
                if (f) { fwrite(dst, COVER_BYTES, 1, f); fclose(f); }
            }
            free(data);
        }
        if (i % 3 == 2) s_dirty = true;
    }
    s_dirty = true;
}

static void do_shelf(void) {
    set_view(V_LOADING, "正在同步书架…");
    esp_err_t err = weread_renew();
    if (err != ESP_OK && !weread_logged_in()) {
        xQueueSend(s_queue, &(cmd_t){ CMD_LOGIN }, 0);
        return;
    }
    int n = 0;
    // 网络请求不持锁，拉完再换进来。/ Fetch without the lock, then swap in.
    weread_book_t* tmp = heap_caps_calloc(WR_MAX, sizeof(weread_book_t), MALLOC_CAP_SPIRAM);
    err = tmp ? weread_shelf(tmp, WR_MAX, &n) : ESP_ERR_NO_MEM;
    if (err == ESP_OK) {
        lock();
        memcpy(s_books, tmp, sizeof(weread_book_t) * WR_MAX);
        s_count = n;
        memset(s_cover_ok, 0, sizeof(s_cover_ok));
        s_page = 0;
        unlock();
    }
    free(tmp);
    if (err != ESP_OK) {
        if (!weread_logged_in() || err == ESP_ERR_INVALID_STATE) { xQueueSend(s_queue, &(cmd_t){ CMD_LOGIN }, 0); return; }
        set_view(V_ERROR, err == ESP_ERR_NOT_ALLOWED ? "正在对时，稍后点按重试" : "书架同步失败，点按重试");
        return;
    }
    set_view(V_SHELF, NULL);
    fetch_covers();
}

static void do_login(void) {
    set_view(V_LOADING, "正在获取登录二维码…");
    char url[sizeof(s_qr_url)];
    if (weread_login_begin(url, sizeof(url)) != ESP_OK) {
        set_view(V_ERROR, "获取二维码失败，点按重试");
        return;
    }
    lock();
    snprintf(s_qr_url, sizeof(s_qr_url), "%s", url);
    s_qr_new = true;
    unlock();
    set_view(V_LOGIN, "微信扫一扫登录");
    while (!s_quit) {
        weread_login_state_t st = weread_login_poll(5000);
        if (st == WEREAD_LOGIN_SCANNED) set_view(V_LOGIN, "已扫码，请在手机上确认");
        else if (st == WEREAD_LOGIN_OK) { do_shelf(); return; }
        else if (st == WEREAD_LOGIN_EXPIRED) { set_view(V_ERROR, "二维码已过期，点按刷新"); return; }
        else if (st == WEREAD_LOGIN_ERROR) { set_view(V_ERROR, "登录失败，点按重试"); return; }
    }
}

static void on_chapter(int done, int total, void* user) {
    (void)user;
    s_done = done;
    s_total = total;
    s_dirty = true;
}

/// 把整本缓存的结果翻成界面文字。/ Turn the cache outcome into UI text.
static void cache_message(esp_err_t err, char* m, size_t n) {
    weread_dl_status_t st;
    weread_cache_status(&st);
    char where[24];
    if (st.chapter > 0) snprintf(where, sizeof(where), "第 %d 章", st.chapter);
    else snprintf(where, sizeof(where), "目录");
    switch (st.reason) {
        case WEREAD_DL_OK:
            if (err != ESP_OK) snprintf(m, n, "下载失败（%s），可稍后重试", esp_err_to_name(err));
            else if (st.skipped) snprintf(m, n, "已下载到本机书架（%d 章无权限已跳过）", st.skipped);
            else snprintf(m, n, "已下载到本机书架");
            break;
        case WEREAD_DL_CANCELLED: snprintf(m, n, "已暂停，已下的章节会保留，可继续下载"); break;
        case WEREAD_DL_NETWORK: snprintf(m, n, "%s网络超时（已重试 3 次），可点继续下载", where); break;
        case WEREAD_DL_AUTH: snprintf(m, n, "登录已过期，请重新扫码登录"); break;
        case WEREAD_DL_CLOCK: snprintf(m, n, "还没对时，请稍后重试"); break;
        case WEREAD_DL_HTTP: snprintf(m, n, "%s服务器拒绝（HTTP %d），稍后可继续下载", where, st.http_status); break;
        case WEREAD_DL_PROTOCOL: snprintf(m, n, "%s返回内容异常，稍后重试", where); break;
        case WEREAD_DL_NO_SPACE: snprintf(m, n, "存储空间不足，清理后可继续下载"); break;
        case WEREAD_DL_STORAGE: snprintf(m, n, "%s写入存储失败，请检查 TF 卡", where); break;
        case WEREAD_DL_NO_MEMORY: snprintf(m, n, "内存不足，请返回后重试"); break;
        case WEREAD_DL_NOTHING: snprintf(m, n, "没有可读的章节（未购买或非会员）"); break;
        default: snprintf(m, n, "下载失败，可稍后重试"); break;
    }
}

static void do_cache(int i) {
    book_store_root_t root;
    if (book_store_upload_root(&root) != ESP_OK) { set_view(V_DETAIL, "存储不可用"); return; }
    s_cancel = false;
    s_done = 0;
    s_total = 0;
    set_view(V_DOWNLOAD, NULL);
    // 下载期间关 Wi-Fi 省电：每章四五次 HTTPS 往返，省电模式下每次都要等 DTIM。
    // No Wi-Fi power save while downloading: four or five HTTPS round trips per chapter each wait for DTIM otherwise.
    esp_wifi_set_ps(WIFI_PS_NONE);
    char out[BOOK_STORE_PATH_MAX];
    esp_err_t err = weread_cache_book(&s_books[i], root.path, out, sizeof(out), on_chapter, NULL, &s_cancel);
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    char m[sizeof(s_msg)];
    cache_message(err, m, sizeof(m));
    const int partial = err == ESP_OK ? 0 : weread_cache_partial(s_books[i].book_id, root.path);
    lock();
    s_partial = partial;
    unlock();
    if (err == ESP_OK) {
        ensure_dirs();
        char p[96];
        index_path(s_books[i].book_id, p, sizeof(p));
        FILE* f = fopen(p, "w");
        if (f) { fputs(out, f); fclose(f); }
        book_store_notify_changed();
        lock();
        snprintf(s_local, sizeof(s_local), "%s", out);
        unlock();
        set_view(V_DETAIL, m);
        return;
    }
    weread_dl_status_t st;
    weread_cache_status(&st);
    // 登录失效：去错误页，点「重试」就重新扫码。/ Session gone: error view, whose retry starts a new QR login.
    if (st.reason == WEREAD_DL_AUTH && !weread_logged_in()) set_view(V_ERROR, m);
    else set_view(V_DETAIL, m);
}

static void do_pull(int i) {
    int ch = 0, pct = 0;
    struct stat st;
    if (weread_get_progress(s_books[i].book_id, &ch, &pct) != ESP_OK || stat(s_local, &st) != 0) {
        set_view(V_DETAIL, "读取云端进度失败");
        return;
    }
    book_progress_t p;
    if (!book_progress_load(s_local, (uint32_t)st.st_size, &p)) {
        memset(&p, 0, sizeof(p));
        p.file_size = (uint32_t)st.st_size;
        p.px = app_settings_book_px();
    }
    p.chapter = (uint16_t)ch;
    p.byte_off = 0;
    p.pct = (uint8_t)pct;
    bool ok = book_progress_save(s_local, &p) == ESP_OK;
    if (ok) book_progress_set_last_path(s_local);
    char m[64];
    snprintf(m, sizeof(m), ok ? "已同步到第 %d 章（%d%%）" : "保存进度失败", ch + 1, pct);
    set_view(V_DETAIL, m);
}

static void do_push(int i) {
    struct stat st;
    book_progress_t p;
    if (stat(s_local, &st) != 0 || !book_progress_load(s_local, (uint32_t)st.st_size, &p)) {
        set_view(V_DETAIL, "本机还没有阅读进度");
        return;
    }
    bool ok = weread_push_progress(s_books[i].book_id, p.chapter, p.pct) == ESP_OK;
    set_view(V_DETAIL, ok ? "已上传本机进度" : "上传进度失败");
}

static void worker(void* arg) {
    (void)arg;
    while (!s_quit) {
        cmd_t cmd;
        if (xQueueReceive(s_queue, &cmd, pdMS_TO_TICKS(500)) != pdTRUE) continue;
        int sel = s_sel;
        switch (cmd) {
            case CMD_SHELF: do_shelf(); break;
            case CMD_LOGIN: do_login(); break;
            case CMD_CACHE: do_cache(sel); break;
            case CMD_PULL: do_pull(sel); break;
            case CMD_PUSH: do_push(sel); break;
        }
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

static void send(cmd_t c) {
    if (s_queue) xQueueSend(s_queue, &c, 0);
}

/* ---- 绘制 / Drawing ---- */

static EpdRect pill(uint8_t* fb, int y, const char* label, bool primary) {
    EpdRect r = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 92 };
    aj_button(fb, r, label, primary);
    if (s_btn_n < 4) s_btn[s_btn_n++] = r;
    return r;
}

static void center_note(uint8_t* fb, aj_icon_t icon, const char* title, const char* sub) {
    const int cy = AJ_H / 2 - 160;
    aj_icon(fb, (AJ_W - 64) / 2, cy, icon, 64, AJ_MUTED, AJ_WHITE);
    aj_text_center_t(fb, AJ_W / 2, cy + 96, AJ_PX_H2, title, true, AJ_T_INK, 15);
    if (sub) aj_text_center_t(fb, AJ_W / 2, cy + 156, AJ_PX_SMALL, sub, false, AJ_T_SUB, 15);
}

static EpdRect cell(int slot) {
    const int gap = (AJ_W - 2 * AJ_MARGIN - COLS * CW) / (COLS - 1);
    return (EpdRect){ AJ_MARGIN + (slot % COLS) * (CW + gap), AJ_BODY_TOP + 20 + (slot / COLS) * (CH + 76), CW, CH };
}

static void draw_book_cover(uint8_t* fb, EpdRect r, int i) {
    if (s_cover_ok[i] == 1) {
        if (r.width == AJ_COVER_W) aj_blit_gray(fb, r.x, r.y, r.width, r.height, s_covers + (size_t)i * COVER_BYTES, AJ_COVER_W);
        else {
            // 网格用小一号，取近邻缩放。/ The grid is slightly smaller; nearest-neighbour scale.
            // 临时缓冲放 PSRAM：放静态区会吃掉 39 KB 内部内存，Wi-Fi 和网页服务就不够用了。
            // Temporary buffer in PSRAM: a static one costs 39 KB of internal RAM that Wi-Fi and HTTP need.
            uint8_t* tmp = heap_caps_malloc((size_t)r.width * r.height, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!tmp) return;
            const uint8_t* src = s_covers + (size_t)i * COVER_BYTES;
            for (int y = 0; y < r.height; y++)
                for (int x = 0; x < r.width; x++)
                    tmp[y * r.width + x] = src[(y * AJ_COVER_H / r.height) * AJ_COVER_W + x * AJ_COVER_W / r.width];
            aj_blit_gray(fb, r.x, r.y, r.width, r.height, tmp, r.width);
            free(tmp);
        }
    } else {
        aj_generated_cover(fb, r, s_books[i].title, s_books[i].author);
    }
}

static void render_shelf(uint8_t* fb) {
    if (s_count == 0) { center_note(fb, AJ_ICON_WEREAD, "书架是空的", "在手机微信读书里加书后再来"); return; }
    int pages = (s_count + PER_PAGE - 1) / PER_PAGE;
    if (s_page >= pages) s_page = pages - 1;
    for (int slot = 0; slot < PER_PAGE; slot++) {
        int i = s_page * PER_PAGE + slot;
        if (i >= s_count) break;
        EpdRect c = cell(slot);
        draw_book_cover(fb, c, i);
        aj_text_fit_t(fb, c.x, c.y + c.height + 10, c.width, AJ_PX_TINY, s_books[i].title, false, AJ_T_INK, 15);
        if (s_books[i].progress_pct > 0)
            aj_progress(fb, (EpdRect){ c.x, c.y + c.height + 44, c.width, 5 }, s_books[i].progress_pct, AJ_LINE);
    }
    aj_dots(fb, AJ_W / 2, AJ_H - 46, pages, s_page);
}

static void render_detail(uint8_t* fb) {
    const weread_book_t* b = &s_books[s_sel];
    EpdRect c = { AJ_MARGIN, AJ_BODY_TOP + 10, AJ_COVER_W, AJ_COVER_H };
    aj_fill(fb, (EpdRect){ c.x + 6, c.y + 6, c.width, c.height }, AJ_LINE);
    draw_book_cover(fb, c, s_sel);
    const int tx = c.x + c.width + 34, tw = AJ_W - AJ_MARGIN - tx;
    int y = aj_text_wrap_t(fb, tx, c.y + 6, tw, AJ_PX_H2, AJ_PX_H2 + 12, b->title, 3, true, AJ_T_INK, 15);
    if (b->author[0]) y = aj_text_wrap_t(fb, tx, y + 4, tw, AJ_PX_SMALL, AJ_PX_SMALL + 8, b->author, 2, false, AJ_T_SUB, 15);
    char pct[32];
    if (b->progress_pct >= 0) {
        snprintf(pct, sizeof(pct), "云端进度 %d%%", b->progress_pct);
        aj_text_t(fb, tx, c.y + c.height - 56, AJ_PX_SMALL, pct, false, AJ_T_SUB, 15);
        aj_progress(fb, (EpdRect){ tx, c.y + c.height - 14, tw, 8 }, b->progress_pct, AJ_LINE);
    }
    int by = c.y + c.height + 70;
    bool local = s_local[0] != 0;
    if (local) {
        pill(fb, by, "打开阅读", true);
        pill(fb, by + 116, "从云端同步进度", false);
        pill(fb, by + 232, "上传本机进度", false);
        pill(fb, by + 348, "重新下载", false);
    } else if (s_partial > 0) {
        char label[48];
        snprintf(label, sizeof(label), "继续下载（已下 %d 章）", s_partial);
        pill(fb, by, label, true);
    } else {
        pill(fb, by, "下载到本机书架", true);
    }
    // 失败原因可能较长，最多折两行。/ Failure reasons can be long: wrap to at most two lines.
    if (s_msg[0])
        aj_text_wrap_t(fb, AJ_MARGIN, AJ_H - 112, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10, s_msg, 2, false,
                       AJ_T_SUB, 15);
}

static void render_download(uint8_t* fb) {
    const weread_book_t* b = &s_books[s_sel];
    EpdRect c = { (AJ_W - AJ_COVER_W) / 2, AJ_BODY_TOP + 40, AJ_COVER_W, AJ_COVER_H };
    draw_book_cover(fb, c, s_sel);
    int y = c.y + c.height + 40;
    aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_H2, "正在下载", true, AJ_T_INK, 15);
    char t[48];
    if (s_total > 0) snprintf(t, sizeof(t), "第 %d / %d 章", s_done, s_total);
    else snprintf(t, sizeof(t), "正在读取目录…");
    aj_text_center_t(fb, AJ_W / 2, y + 64, AJ_PX_SMALL, t, false, AJ_T_SUB, 15);
    aj_progress(fb, (EpdRect){ AJ_MARGIN + 40, y + 120, AJ_W - 2 * AJ_MARGIN - 80, 12 },
                s_total ? s_done * 100 / s_total : 0, AJ_LINE);
    weread_dl_status_t st;
    weread_cache_status(&st);
    char note[64] = "";
    if (st.offline) snprintf(note, sizeof(note), "Wi-Fi 已断开，等待重连…");
    else if (st.retry) snprintf(note, sizeof(note), "网络不稳，正在重试（第 %d 次）", st.retry);
    else if (st.cached) snprintf(note, sizeof(note), "已复用 %d 章，接着下载", st.cached);
    if (note[0]) aj_text_center_t(fb, AJ_W / 2, y + 160, AJ_PX_SMALL, note, false, AJ_T_SUB, 15);
    (void)b;
    pill(fb, AJ_H - 170, "取消", false);
}

static void wr_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    lock();
    s_btn_n = 0;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    const char* who = weread_user_name();
    aj_header(fb, s_view == V_DETAIL || s_view == V_DOWNLOAD ? "书籍详情" : "微信读书", true,
              (s_view == V_SHELF && who && who[0]) ? who : NULL);
    switch (s_view) {
        case V_NO_WIFI:
            center_note(fb, AJ_ICON_WIFI, "还没有连过 Wi-Fi", "先在「传书」里选择网络并输入密码");
            pill(fb, AJ_H / 2 + 120, "去连接 Wi-Fi", true);
            break;
        case V_CONNECTING: {
            char t[64];
            snprintf(t, sizeof(t), "正在连接 %s", s_ssid);
            center_note(fb, AJ_ICON_WIFI, t, NULL);
            break;
        }
        case V_NOTICE: {
            int y = AJ_BODY_TOP + 40;
            aj_text_t(fb, AJ_MARGIN, y, AJ_PX_H2, "使用前请知悉", true, AJ_T_INK, 15);
            static const char* const lines[] = {
                "通过微信读书网页接口登录，不是官方客户端。",
                "频繁使用可能触发风控，账号风险由你自行承担。",
                "下载的书只供本人在本机阅读，请勿传播。",
                "只能读取账号已购买或会员可读的章节。",
            };
            y += 90;
            for (int i = 0; i < 4; i++) {
                aj_round_fill(fb, (EpdRect){ AJ_MARGIN, y + 14, 10, 10 }, 5, AJ_INK);
                y = aj_text_wrap_t(fb, AJ_MARGIN + 30, y, AJ_W - 2 * AJ_MARGIN - 30, AJ_PX_BODY, AJ_PX_BODY + 14,
                                   lines[i], 3, false, AJ_T_INK, 15) + 18;
            }
            pill(fb, AJ_H - 300, "同意并继续", true);
            pill(fb, AJ_H - 184, "返回", false);
            break;
        }
        case V_LOGIN: {
            EpdRect q = { (AJ_W - 420) / 2, AJ_BODY_TOP + 60, 420, 420 };
            aj_round_stroke(fb, (EpdRect){ q.x - 20, q.y - 20, q.width + 40, q.height + 40 }, 28, 3, AJ_LINE);
            ui_wifi_qr_draw(fb, q);
            aj_text_center_t(fb, AJ_W / 2, q.y + q.height + 70, AJ_PX_H2, s_msg, true, AJ_T_INK, 15);
            aj_text_center_t(fb, AJ_W / 2, q.y + q.height + 136, AJ_PX_SMALL, "手机微信扫码，在微信读书里确认", false, AJ_T_SUB, 15);
            break;
        }
        case V_LOADING: center_note(fb, AJ_ICON_REFRESH, s_msg, NULL); break;
        case V_SHELF: render_shelf(fb); break;
        case V_DETAIL: render_detail(fb); break;
        case V_DOWNLOAD: render_download(fb); break;
        case V_ERROR:
            center_note(fb, AJ_ICON_INFO, s_msg, NULL);
            pill(fb, AJ_H / 2 + 120, "重试", true);
            break;
    }
    unlock();
}

/* ---- 生命周期 / Lifecycle ---- */

static uint64_t free_bytes(void* arg) { return book_store_free_bytes(arg); }
static book_store_root_t s_root;

static void wr_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_queue) s_queue = xQueueCreate(4, sizeof(cmd_t));
    if (!s_books) s_books = heap_caps_calloc(WR_MAX, sizeof(weread_book_t), MALLOC_CAP_SPIRAM);
    if (!s_covers) s_covers = heap_caps_malloc((size_t)WR_MAX * COVER_BYTES, MALLOC_CAP_SPIRAM);
    weread_init();
    s_quit = false;
    s_cancel = false;
    s_net_started = s_net_ready = false;
    s_msg[0] = 0;
    bool configured = false;
    read_pico_transfer_get_saved_wifi(s_ssid, &configured);
    if (!configured) { s_view = V_NO_WIFI; return; }
    s_view = ajie_prefs_weread_ok() ? V_CONNECTING : V_NOTICE;
    s_net_pending = true;
    // 工作任务等 Wi-Fi 起来以后再建：Wi-Fi 初始化要一大块内部内存，先占栈会让它失败。
    // Create the worker only after Wi-Fi is up: Wi-Fi init needs a large block of internal RAM.
}

static void wr_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    s_quit = true;
    s_cancel = true;
    // 等工作任务收尾再关网络，最多 20 秒（一次网络请求的超时）。
    // Wait for the worker before stopping the network, up to 20 s (one request timeout).
    for (int i = 0; i < 200 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (s_queue) xQueueReset(s_queue);
    if (s_net_started) read_pico_transfer_stop();
    s_net_started = false;
    ui_wifi_qr_clear();
    // 离页释放大缓存（封面约 2.7 MB），否则阅读器解析书会内存不足。
    // Free the large caches on exit (about 2.7 MB of covers), or the reader runs out of memory parsing books.
    if (!s_task) {
        free(s_covers);
        s_covers = NULL;
        free(s_books);
        s_books = NULL;
        s_count = 0;
        memset(s_cover_ok, 0, sizeof(s_cover_ok));
    }
}

static app_redraw_t wr_tick(app_ctx_t* ctx) {
    if (s_net_pending && s_view != V_NOTICE) {
        s_net_pending = false;
        if (book_store_upload_root(&s_root) == ESP_OK) {
            read_pico_transfer_cfg_t cfg = { .mode = READ_PICO_TRANSFER_MODE_STA, .root_dir = s_root.path,
                .is_flash = s_root.is_flash, .file_limit = book_store_file_limit(&s_root),
                .free_bytes_cb = free_bytes, .free_bytes_ctx = &s_root, .file_changed_cb = book_progress_forget,
                .hooks = ajie_web_hooks(),
                // 只要 Wi-Fi，不开网页服务：省下 HTTP 任务 12 KB 栈和套接字，留给 TLS 与下载工作任务。
                // Wi-Fi only, no web server: saves the HTTP task's 12 KB stack and sockets for TLS and the worker.
                .no_http = true };
            esp_err_t err = read_pico_transfer_start(&cfg);
            s_net_started = err == ESP_OK;
            if (err != ESP_OK) {
                char m[96];
                snprintf(m, sizeof(m), "无法启动 Wi-Fi（%s），点按重试", esp_err_to_name(err));
                set_view(V_ERROR, m);
                ESP_LOGW(TAG, "net %s, internal free %u", esp_err_to_name(err),
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            }
        }
    }
    // 一直驱动重连：掉线后只有 service_poll 会再调 esp_wifi_connect，否则长时间下载中途断网就再也连不回来。
    // Keep driving reconnects: after a drop only service_poll calls esp_wifi_connect again; without it a
    // long download that loses Wi-Fi never gets it back.
    if (s_net_started && esp_timer_get_time() - s_poll_us >= 500000) {
        s_poll_us = esp_timer_get_time();
        read_pico_transfer_service_poll();
    }
    if (s_net_started && !s_net_ready) {
        read_pico_transfer_status_t st = {0};
        read_pico_transfer_get_status(&st);
        if (st.network_ready) {
            s_net_ready = true;
            // 时钟没对上（签名要用）就让 SNTP 立刻重试，不等它的退避。/ Clock not set (signing needs it): kick SNTP now.
            if (time(NULL) < 1704067200) esp_sntp_restart();
            if (!s_task && xTaskCreatePinnedToCore(worker, "weread", 16384, NULL, 4, &s_task, 1) != pdPASS) {
                s_task = NULL;
                set_view(V_ERROR, "内存不足，无法启动微信读书");
                return APP_REDRAW_PAGE;
            }
            send(weread_logged_in() ? CMD_SHELF : CMD_LOGIN);
        }
    }
    if (s_qr_new) {
        lock();
        s_qr_new = false;
        // 登录网址是 https 外网地址，不能用只认局域网地址的 prepare_url。/ The login URL is https, which prepare_url rejects.
        if (!ui_wifi_qr_prepare_text(s_qr_url)) ESP_LOGW(TAG, "QR encode failed");
        s_dirty = true;
        unlock();
    }
    if (s_dirty && !(ctx->touch && ctx->touch->touched)) {
        s_dirty = false;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static int button_hit(uint16_t x, uint16_t y) {
    for (int i = 0; i < s_btn_n; i++) if (ui_rect_hit(s_btn[i], x, y)) return i;
    return -1;
}

static app_redraw_t wr_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    view_t v = s_view;
    if (v == V_SHELF && (ev->type == UI_GESTURE_SWIPE_L || ev->type == UI_GESTURE_SWIPE_R)) {
        int pages = (s_count + PER_PAGE - 1) / PER_PAGE;
        int next = s_page + (ev->type == UI_GESTURE_SWIPE_L ? 1 : -1);
        if (next < 0 || next >= pages) return APP_REDRAW_NONE;
        s_page = next;
        return APP_REDRAW_PAGE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const uint16_t x = ev->x0, y = ev->y0;
    int b = button_hit(x, y);
    if (ui_rect_hit(aj_header_back_rect(), x, y)) {
        if (v == V_DETAIL) { s_msg[0] = 0; s_view = V_SHELF; return APP_REDRAW_PAGE; }
        if (v == V_DOWNLOAD) { s_cancel = true; return APP_REDRAW_NONE; }
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    switch (v) {
        case V_NO_WIFI: if (b == 0) { app_transfer_open_wifi_setup(); ctx->request_app = &app_transfer; } break;
        case V_NOTICE:
            if (b == 0) { ajie_prefs_set_weread_ok(); s_view = V_CONNECTING; return APP_REDRAW_PAGE; }
            if (b == 1) ctx->request_return = true;
            break;
        case V_ERROR:
            if (b == 0 && s_net_ready) { send(weread_logged_in() ? CMD_SHELF : CMD_LOGIN); }
            else if (b == 0) {
                if (s_net_started) { read_pico_transfer_stop(); s_net_started = false; }
                s_net_pending = true;
                s_view = V_CONNECTING;
                return APP_REDRAW_PAGE;
            }
            break;
        case V_SHELF:
            for (int slot = 0; slot < PER_PAGE; slot++) {
                int i = s_page * PER_PAGE + slot;
                EpdRect c = cell(slot);
                c.height += 50;
                if (i < s_count && ui_rect_hit(c, x, y)) {
                    s_sel = i;
                    s_msg[0] = 0;
                    if (!local_copy(s_books[i].book_id, s_local, sizeof(s_local))) s_local[0] = 0;
                    s_partial = s_local[0] || !s_root.path[0] ? 0 : weread_cache_partial(s_books[i].book_id, s_root.path);
                    s_view = V_DETAIL;
                    return APP_REDRAW_PAGE;
                }
            }
            break;
        case V_DETAIL:
            if (s_local[0]) {
                if (b == 0) {
                    app_book_open_direct(s_local);
                    ctx->request_app = &app_book;
                } else if (b == 1) send(CMD_PULL);
                else if (b == 2) send(CMD_PUSH);
                else if (b == 3) send(CMD_CACHE);
            } else if (b == 0) send(CMD_CACHE);
            break;
        case V_DOWNLOAD: if (b == 0) s_cancel = true; break;
        default: break;
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_weread = {
    .title = "微信读书 WeRead",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = wr_enter,
    .on_exit = wr_exit,
    .render = wr_render,
    .on_gesture = wr_gesture,
    .on_tick = wr_tick,
};
