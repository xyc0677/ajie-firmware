/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 同步与书源：KOReader 进度同步（开关、测试登录、注册、上传全部进度）、OPDS 书库与 WebDAV 浏览下载、
 * OPDS 搜索（屏幕键盘输入，OpenSearch 模板）、断线续传、备份统计和进度到 WebDAV。地址账号在传书网页里填
 * （有坚果云、Alist、古登堡等预设），这里只显示和开关。
 * 网络在工作任务里做，主循环只画图和读状态（结构同微信读书页）。
 *
 * AJie sync and sources: KOReader progress sync (switches, login test, register, push all), OPDS and
 * WebDAV browsing and downloads, OPDS search (on-screen keyboard, OpenSearch templates), resumable
 * downloads, and a WebDAV backup of stats and progress. Addresses and accounts are
 * entered on the transfer page; this page only shows and toggles them. Networking runs in a worker;
 * the loop only paints and reads state (same structure as the WeRead page).
 *
 * 冻结：只在用户点按时联网；离页时取消任务并关闭网络。
 * Frozen: Network only on user taps; leaving the page cancels work and stops networking.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_feeds.h"
#include "ajie_httpx.h"
#include "ajie_kosync.h"
#include "ajie_session.h"
#include "ajie_sync_cfg.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_transfer.h"
#include "book_store.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define PER_PAGE 9
#define ROW_H 96
#define DEPTH_MAX 8
#define HIT_MAX 12

typedef enum { V_HOME, V_KOSYNC, V_NO_WIFI, V_CONNECT, V_BUSY, V_LIST, V_DL, V_RESULT, V_SEARCH } view_t;
typedef enum { CMD_NONE = 0, CMD_AUTH, CMD_REG, CMD_PUSH_ALL, CMD_LIST, CMD_DL, CMD_BACKUP, CMD_SEARCH } cmd_t;

#define QUERY_MAX 48

static view_t s_view, s_back;     // s_back：结果页点“好”回到哪 / Where the result page returns
static aj_src_t s_src;
static aj_feed_t *s_feed, *s_tmp;  // PSRAM：标题与下一页链接不占内部内存 / PSRAM keeps titles and links out of internal RAM
static char (*s_stack)[AJ_FEED_HREF_MAX];
static int s_depth, s_page, s_sel;
static char s_msg[120];
static char s_ssid[33];
static char s_path[BOOK_STORE_PATH_MAX];
static volatile size_t s_done, s_total;
static volatile bool s_dirty, s_cancel, s_quit, s_notify;
static bool s_net, s_ready;
static cmd_t s_wait;              // 等联网后再发 / Sent once the network is up
static bool s_flush_once;
static TaskHandle_t s_task;
static QueueHandle_t s_queue;
static SemaphoreHandle_t s_lock;
static EpdRect s_hit[HIT_MAX];
static int s_hit_n;
static char* s_find;              // PSRAM：当前书库的搜索链接 / PSRAM: the catalog's search link
static char s_query[QUERY_MAX + 1];
static bool s_upper;
static EpdRect s_area;            // 打字时只刷输入框或键盘 / Typing pushes only the field or the keys

static bool mem_ok(void) { return s_feed && s_tmp && s_feed->items && s_tmp->items && s_stack && s_find; }

static void lock(void) { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_lock); }

static void set_view(view_t v, const char* msg) {
    lock();
    s_view = v;
    if (msg) snprintf(s_msg, sizeof(s_msg), "%s", msg);
    s_dirty = true;
    unlock();
}

static void result(view_t back, const char* msg) {
    lock();
    s_back = back;
    unlock();
    set_view(V_RESULT, msg);
}

static const char* err_text(esp_err_t err) {
    switch (err) {
        case ESP_ERR_INVALID_STATE: return "账号或密码不对";
        case ESP_ERR_NOT_SUPPORTED: return "还没设置，请先在传书网页里填写";
        case ESP_ERR_NOT_FOUND: return "服务器上没有找到";
        case ESP_ERR_INVALID_SIZE: return "文件太大，存储空间不够";
        case ESP_ERR_NO_MEM: return "内存不足";
        case ESP_ERR_INVALID_RESPONSE: return "服务器返回了错误";
        default: return "网络连接失败，请稍后重试";
    }
}

/* ---- 工作任务 / Worker ---- */

static void on_bytes(size_t done, size_t total, void* user) {
    (void)user;
    s_done = done;
    s_total = total;
    static size_t last;
    if (done - last > 48 * 1024 || done < last) { last = done; s_dirty = true; }
}

static void push_one(const char* path, const book_progress_t* p, void* user) {
    int* n = user;
    if (s_quit) return;
    if (ajie_kosync_push(path, p->pct, p->chapter) == ESP_OK) n[0]++;
    else n[1]++;
    char m[48];
    snprintf(m, sizeof(m), "已上传 %d 本…", n[0]);
    set_view(V_BUSY, m);
}

static void do_list(void) {
    set_view(V_BUSY, "正在读取目录…");
    const char* url = s_depth > 0 ? s_stack[s_depth - 1] : "";
    esp_err_t err = ajie_feed_list(s_src, url, s_tmp);
    if (err != ESP_OK) {
        // 进不去的子目录退回上一层。/ Step back out of a folder that failed to load.
        lock();
        if (s_depth > 0) s_depth--;
        unlock();
        result(s_feed->count || s_depth > 0 ? V_LIST : V_HOME, err_text(err));
        return;
    }
    lock();
    aj_feed_t* t = s_feed;
    s_feed = s_tmp;
    s_tmp = t;
    s_page = 0;
    if (s_feed->search[0]) snprintf(s_find, AJ_FEED_HREF_MAX, "%s", s_feed->search);  // 子目录没有就沿用 / Keep the root's
    unlock();
    set_view(V_LIST, "");
}

static void do_search(void) {
    set_view(V_BUSY, "正在搜索…");
    char* url = heap_caps_malloc(AJ_FEED_HREF_MAX, MALLOC_CAP_SPIRAM);
    char* link = heap_caps_malloc(AJ_FEED_HREF_MAX, MALLOC_CAP_SPIRAM);
    if (!url || !link) { free(url); free(link); result(V_LIST, err_text(ESP_ERR_NO_MEM)); return; }
    char q[QUERY_MAX + 1];
    lock();
    snprintf(link, AJ_FEED_HREF_MAX, "%s", s_find);
    snprintf(q, sizeof(q), "%s", s_query);
    unlock();
    esp_err_t err = ajie_feed_search(s_src, link, q, s_tmp, url, AJ_FEED_HREF_MAX);
    if (err == ESP_OK) {
        lock();
        // 结果当成一层目录压栈，返回键回到搜索前。/ Push the results as a level so Back returns to where we were.
        if (s_depth >= DEPTH_MAX) { memmove(s_stack[0], s_stack[1], (size_t)(DEPTH_MAX - 1) * AJ_FEED_HREF_MAX); s_depth--; }
        snprintf(s_stack[s_depth++], AJ_FEED_HREF_MAX, "%s", url);
        if (!s_tmp->title[0] || s_tmp->count == 0) snprintf(s_tmp->title, sizeof(s_tmp->title), "搜索：%s", q);
        aj_feed_t* t = s_feed;
        s_feed = s_tmp;
        s_tmp = t;
        s_page = 0;
        unlock();
        set_view(V_LIST, "");
    } else result(V_LIST, err == ESP_ERR_NOT_FOUND ? "这个书库不支持搜索" : err_text(err));
    free(url);
    free(link);
}

static void do_download(int i) {
    aj_feed_item_t* it = heap_caps_malloc(sizeof(*it), MALLOC_CAP_SPIRAM);
    if (!it) return;
    lock();
    *it = s_feed->items[i];
    unlock();
    s_done = s_total = 0;
    s_cancel = false;
    set_view(V_DL, it->title);
    char path[BOOK_STORE_PATH_MAX];
    esp_err_t err = ajie_feed_download(s_src, it, path, sizeof(path), on_bytes, NULL, &s_cancel);
    free(it);
    if (err == ESP_OK) {
        lock();
        snprintf(s_path, sizeof(s_path), "%s", path);
        unlock();
        s_notify = true;
        result(V_LIST, "已下载到书架");
    } else {
        lock();
        s_path[0] = 0;
        unlock();
        result(V_LIST, s_cancel ? "已取消下载" : err == ESP_ERR_INVALID_RESPONSE ? "下载失败：不是有效的书籍文件" : err_text(err));
    }
}

static void worker(void* arg) {
    (void)arg;
    while (!s_quit) {
        cmd_t cmd;
        if (xQueueReceive(s_queue, &cmd, pdMS_TO_TICKS(500)) != pdTRUE) continue;
        // 顺手补传阅读器攒下的进度。/ Flush progress the reader queued while offline.
        if (!s_flush_once && ajie_kosync_enabled() && ajie_kosync_pending_count() > 0) {
            s_flush_once = true;
            ajie_kosync_flush_pending();
        }
        esp_err_t err;
        int n[2] = { 0, 0 };
        char m[96];
        switch (cmd) {
            case CMD_AUTH:
                set_view(V_BUSY, "正在登录…");
                err = ajie_kosync_auth();
                result(V_KOSYNC, err == ESP_OK ? "登录成功" : err_text(err));
                break;
            case CMD_REG:
                set_view(V_BUSY, "正在注册…");
                err = ajie_kosync_register();
                result(V_KOSYNC, err == ESP_OK ? "注册成功，已可同步" : err == ESP_ERR_INVALID_STATE ? "用户名已被注册" : err_text(err));
                break;
            case CMD_PUSH_ALL:
                set_view(V_BUSY, "正在上传进度…");
                err = ajie_kosync_auth();
                if (err != ESP_OK) { result(V_KOSYNC, err_text(err)); break; }
                ajie_books_with_progress(push_one, n, &s_quit);
                snprintf(m, sizeof(m), n[1] ? "已上传 %d 本，%d 本失败" : "已上传 %d 本的进度", n[0], n[1]);
                result(V_KOSYNC, m);
                break;
            case CMD_LIST: do_list(); break;
            case CMD_DL: do_download(s_sel); break;
            case CMD_SEARCH: do_search(); break;
            case CMD_BACKUP:
                set_view(V_BUSY, "正在备份到 WebDAV…");
                err = ajie_dav_backup(&n[0]);
                if (err == ESP_OK) snprintf(m, sizeof(m), "已备份统计和 %d 本书的进度", n[0]);
                result(V_HOME, err == ESP_OK ? m : err_text(err));
                break;
            default: break;
        }
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

// 需要联网的命令：没连上就先连，连上后再发。/ Network commands: connect first if needed, then send.
static void run(cmd_t c) {
    if (s_ready && s_task) { xQueueSend(s_queue, &c, 0); return; }
    if (s_ready) { result(V_HOME, "内存不足，无法联网"); return; }
    s_wait = c;
    if (!s_net) {
        aj_net_state_t st = ajie_session_begin();
        if (st == AJ_NET_NO_WIFI) { s_wait = CMD_NONE; s_view = V_NO_WIFI; return; }
        if (st == AJ_NET_FAILED) { s_wait = CMD_NONE; ajie_session_end(); result(s_view == V_LIST || s_view == V_SEARCH ? V_LIST : V_HOME, "无法启动 Wi-Fi，请重试"); return; }
        s_net = true;
    }
    s_view = V_CONNECT;
}

/* ---- 绘制 / Drawing ---- */

static void hit(EpdRect r) { if (s_hit_n < HIT_MAX) s_hit[s_hit_n++] = r; }

static EpdRect pill(uint8_t* fb, int y, const char* label, bool primary) {
    EpdRect r = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 88 };
    aj_button(fb, r, label, primary);
    hit(r);
    return r;
}

static void center_note(uint8_t* fb, aj_icon_t icon, const char* title, const char* sub) {
    const int cy = AJ_H / 2 - 180;
    aj_icon(fb, (AJ_W - 64) / 2, cy, icon, 64, AJ_INK, AJ_WHITE);
    aj_text_wrap_t(fb, AJ_MARGIN, cy + 96, AJ_W - 2 * AJ_MARGIN, AJ_PX_H2, AJ_PX_H2 + 12, title, 3, true, AJ_T_INK, 15);
    if (sub) aj_text_wrap_t(fb, AJ_MARGIN, cy + 220, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10, sub, 3, false, AJ_T_INK, 15);
}

static int row(uint8_t* fb, int y, aj_icon_t icon, const char* label, const char* value, bool chevron) {
    EpdRect r;
    y = aj_list_row(fb, y, icon, label, value, chevron, false, &r);
    hit(r);
    return y;
}

static int switch_row(uint8_t* fb, int y, const char* label, bool on) {
    EpdRect r;
    int ny = aj_list_row(fb, y, AJ_ICON_COUNT, label, NULL, false, false, &r);
    aj_switch(fb, AJ_W - AJ_MARGIN, y + ROW_H / 2, on);
    hit(r);
    return ny;
}

static void render_home(uint8_t* fb) {
    char v[64];
    int y = AJ_BODY_TOP;
    y = aj_section(fb, y, "阅读进度");
    ajie_sync_cfg_label(AJ_SRC_KOSYNC, v, sizeof(v));
    bool set = strcmp(v, "未设置") != 0;
    y = row(fb, y, AJ_ICON_REFRESH, "KOReader 同步", !set ? v : ajie_kosync_enabled() ? "已开启" : "已关闭", true);
    y = aj_section(fb, y, "书源");
    ajie_sync_cfg_label(AJ_SRC_OPDS1, v, sizeof(v));
    y = row(fb, y, AJ_ICON_LIBRARY, "OPDS 书库 1", v, true);
    ajie_sync_cfg_label(AJ_SRC_OPDS2, v, sizeof(v));
    y = row(fb, y, AJ_ICON_LIBRARY, "OPDS 书库 2", v, true);
    ajie_sync_cfg_label(AJ_SRC_DAV, v, sizeof(v));
    y = row(fb, y, AJ_ICON_STORAGE, "WebDAV", v, true);
    y = aj_section(fb, y, "备份");
    y = row(fb, y, AJ_ICON_CHART, "备份统计和进度到 WebDAV", NULL, true);
    aj_text_wrap_t(fb, AJ_MARGIN, y + 36, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, AJ_PX_SMALL + 10,
                   "地址、账号和密码请在传书网页的「设备」里填写；有坚果云、Alist、Nextcloud、群晖和古登堡等预设可选", 3, false, AJ_T_INK, 15);
}

static void render_kosync(uint8_t* fb) {
    char v[64];
    aj_src_cfg_t* c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
    int y = AJ_BODY_TOP;
    y = switch_row(fb, y, "开启同步", ajie_kosync_enabled());
    y = switch_row(fb, y, "开书拉取，合书上传", ajie_kosync_auto());
    {
        static const char* const cf[] = { "询问", "自动跳转", "忽略" };
        y = row(fb, y, AJ_ICON_COUNT, "其他设备进度更新时", cf[ajie_kosync_conflict_mode()], false);
    }
    if (c) {
        bool ok = ajie_sync_cfg_get(AJ_SRC_KOSYNC, c);
        ajx_host(c->url, v, sizeof(v));
        y = aj_list_row(fb, y, AJ_ICON_COUNT, "服务器", v, false, false, NULL);
        y = aj_list_row(fb, y, AJ_ICON_COUNT, "账号", ok ? c->user : "未设置", false, false, NULL);
        memset(c, 0, sizeof(*c));
        free(c);
    }
    snprintf(v, sizeof(v), "%d 条", ajie_kosync_pending_count());
    y = aj_list_row(fb, y, AJ_ICON_COUNT, "待上传", v, false, true, NULL);
    y += 40;
    pill(fb, y, "测试登录", true);
    pill(fb, y + 112, "注册账号", false);
    pill(fb, y + 224, "上传全部本机进度", false);
}

#define FOOT_Y (AJ_BODY_TOP + PER_PAGE * ROW_H + 24)
#define FOOT_BW 180

static bool can_search(void) { return s_src != AJ_SRC_DAV && s_find && s_find[0]; }

// 底部：上一页 / 搜索（书库支持时）/ 下一页（含 OPDS 的下一批），页码在按钮下面。
// Footer: prev / search (when the catalog supports it) / next (including OPDS next); page number below.
static void list_footer(uint8_t* fb, int pages) {
    const int by = FOOT_Y;
    const bool more = s_page + 1 < pages || s_feed->next[0];
    char t[32];
    snprintf(t, sizeof(t), "%d / %d%s", s_page + 1, pages > 0 ? pages : 1, s_feed->next[0] ? "+" : "");
    if (can_search()) {
        aj_button(fb, (EpdRect){ (AJ_W - FOOT_BW) / 2, by, FOOT_BW, 80 }, "搜索", true);
        aj_text_center_t(fb, AJ_W / 2, by + 92, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    } else aj_text_center_t(fb, AJ_W / 2, by + 24, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
    if (s_page > 0) aj_button(fb, (EpdRect){ AJ_MARGIN, by, FOOT_BW, 80 }, "上一页", false);
    if (more) aj_button(fb, (EpdRect){ AJ_W - AJ_MARGIN - FOOT_BW, by, FOOT_BW, 80 }, "下一页", false);
}

static void render_list(uint8_t* fb) {
    if (s_feed->count == 0) {
        center_note(fb, AJ_ICON_LIBRARY, "这里是空的", NULL);
        if (can_search()) list_footer(fb, 1);
        return;
    }
    int pages = (s_feed->count + PER_PAGE - 1) / PER_PAGE;
    if (s_page >= pages) s_page = pages - 1;
    for (int k = 0; k < PER_PAGE; k++) {
        int i = s_page * PER_PAGE + k;
        if (i >= s_feed->count) break;
        const aj_feed_item_t* it = &s_feed->items[i];
        int y = AJ_BODY_TOP + k * ROW_H;
        bool dir = it->kind == AJ_FEED_FOLDER;
        aj_icon(fb, AJ_MARGIN, y + ROW_H / 2 - 20, dir ? AJ_ICON_STORAGE : AJ_ICON_LIBRARY, 40, AJ_INK, AJ_WHITE);
        int x = AJ_MARGIN + 64, w = AJ_W - AJ_MARGIN - x - (dir ? 44 : 0);
        char sub[72] = "";
        if (it->author[0]) snprintf(sub, sizeof(sub), "%s", it->author);
        else if (!dir) {
            const char* k2 = it->kind == AJ_FEED_EPUB ? "EPUB" : "TXT";
            if (it->size) snprintf(sub, sizeof(sub), "%s · %.1f MB", k2, it->size / 1048576.0);
            else snprintf(sub, sizeof(sub), "%s", k2);
        }
        aj_text_fit_t(fb, x, y + (sub[0] ? 12 : 30), w, AJ_PX_BODY, it->title, false, AJ_T_INK, 15);
        if (sub[0]) aj_text_fit_t(fb, x, y + 56, w, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
        if (dir) aj_icon(fb, AJ_W - AJ_MARGIN - 30, y + ROW_H / 2 - 20, AJ_ICON_CHEVRON, 40, AJ_INK, AJ_WHITE);
        aj_hline(fb, x, y + ROW_H - 1, AJ_W - AJ_MARGIN - x, AJ_INK);
        hit((EpdRect){ 0, y, AJ_W, ROW_H });
    }
    list_footer(fb, pages);
}

static void render_dl(uint8_t* fb) {
    int y = AJ_BODY_TOP + 120;
    aj_icon(fb, (AJ_W - 64) / 2, y, AJ_ICON_LIBRARY, 64, AJ_INK, AJ_WHITE);
    y = aj_text_wrap_t(fb, AJ_MARGIN, y + 100, AJ_W - 2 * AJ_MARGIN, AJ_PX_H2, AJ_PX_H2 + 12, s_msg, 3, true, AJ_T_INK, 15);
    char t[64];
    size_t d = s_done, tot = s_total;
    if (tot) snprintf(t, sizeof(t), "正在下载 %.1f / %.1f MB", d / 1048576.0, tot / 1048576.0);
    else snprintf(t, sizeof(t), "正在下载 %.1f MB", d / 1048576.0);
    aj_text_center_t(fb, AJ_W / 2, y + 40, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
    aj_progress(fb, (EpdRect){ AJ_MARGIN + 40, y + 100, AJ_W - 2 * AJ_MARGIN - 80, 12 }, tot ? (int)(d * 100 / tot) : 0, AJ_INK);
    pill(fb, AJ_H - 170, "取消", false);
}

/* ---- 搜索键盘 / Search keyboard ---- */

// 键盘写法参考 app_transfer.c 的 Wi-Fi 密码键盘：4 行 10 键 + 大写 / 空格 / 退格 + 取消 / 搜索。
// Modeled on the Wi-Fi password keyboard in app_transfer.c: 4 rows of 10, shift / space / backspace, cancel / search.
#define KB_Y 380
#define KB_KH 84
#define KB_GAP 6
#define KB_ROW (KB_KH + 12)

static const char* kb_chars(void) {
    return s_upper ? "1234567890QWERTYUIOPASDFGHJKL'ZXCVBNM-.:" : "1234567890qwertyuiopasdfghjkl'zxcvbnm-.:";
}

// 键位：0..39 字符，40 大写，41 空格，42 退格，43 取消，44 搜索。/ Keys: 0..39 chars, 40 shift, 41 space, 42 bksp, 43 cancel, 44 search.
static EpdRect kb_rect(int id) {
    const int w = AJ_W - 2 * AJ_MARGIN;
    if (id < 40) {
        const int kw = (w - 9 * KB_GAP) / 10;
        return (EpdRect){ AJ_MARGIN + (id % 10) * (kw + KB_GAP), KB_Y + (id / 10) * KB_ROW, kw, KB_KH };
    }
    const int y4 = KB_Y + 4 * KB_ROW, y5 = y4 + KB_ROW + 24;
    if (id == 40) return (EpdRect){ AJ_MARGIN, y4, 150, KB_KH };
    if (id == 41) return (EpdRect){ AJ_MARGIN + 150 + 12, y4, w - 2 * (150 + 12), KB_KH };
    if (id == 42) return (EpdRect){ AJ_W - AJ_MARGIN - 150, y4, 150, KB_KH };
    const int hw = (w - 24) / 2;
    if (id == 43) return (EpdRect){ AJ_MARGIN, y5, hw, 88 };
    return (EpdRect){ AJ_W - AJ_MARGIN - hw, y5, hw, 88 };
}

static void render_search(uint8_t* fb) {
    // 输入框：方块卡，末尾一个实心光标块。/ Field: a block card with a solid cursor block at the end.
    const EpdRect field = { AJ_MARGIN, AJ_BODY_TOP + 30, AJ_W - 2 * AJ_MARGIN, 100 };
    aj_card(fb, field);
    const int fw = field.width - 80;
    const char* tail = s_query;
    while (*tail && aj_text_w(AJ_PX_H2, tail, false) > fw) tail++;
    int tx = field.x + 24;
    if (*tail) aj_text_t(fb, tx, field.y + 24, AJ_PX_H2, tail, false, AJ_T_INK, 15);
    else aj_text_t(fb, tx, field.y + 30, AJ_PX_SMALL, "书名或作者（英文）", false, AJ_T_INK, 15);
    tx += *tail ? aj_text_w(AJ_PX_H2, tail, false) + 6 : 0;
    if (*tail) aj_fill(fb, (EpdRect){ tx, field.y + 24, 16, 44 }, AJ_INK);
    aj_text_t(fb, AJ_MARGIN, field.y + field.height + 26, AJ_PX_TINY,
              "公开书库多为英文书，用英文书名或作者搜索更准", false, AJ_T_INK, 15);
    const char* keys = kb_chars();
    for (int i = 0; i < 40; i++) {
        char label[2] = { keys[i], 0 };
        aj_button(fb, kb_rect(i), label, false);
    }
    aj_button(fb, kb_rect(40), s_upper ? "abc" : "ABC", s_upper);
    aj_button(fb, kb_rect(41), "空格", false);
    aj_button(fb, kb_rect(42), "退格", false);
    aj_button(fb, kb_rect(43), "取消", false);
    aj_button(fb, kb_rect(44), "搜索", true);
}

static const char* view_title(void) {
    switch (s_view) {
        case V_KOSYNC: return "KOReader 同步";
        case V_LIST: return s_feed->title[0] ? s_feed->title : s_src == AJ_SRC_DAV ? "WebDAV" : "OPDS 书库";
        case V_DL: return "下载";
        case V_SEARCH: return "搜索书库";
        default: return "同步与书源";
    }
}

static void sync_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    lock();
    s_hit_n = 0;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char title[AJ_FEED_TITLE_MAX];
    snprintf(title, sizeof(title), "%s", view_title());
    if (aj_text_w(AJ_PX_H1, title, true) > AJ_W - 2 * AJ_MARGIN - 80) {
        // 标题过长就截断，留出返回图标。/ Truncate long titles, leaving room for the back icon.
        size_t n = strlen(title);
        while (n > 0 && aj_text_w(AJ_PX_H1, title, true) > AJ_W - 2 * AJ_MARGIN - 120) {
            do n--; while (n > 0 && ((unsigned char)title[n] & 0xC0) == 0x80);
            title[n] = 0;
        }
    }
    aj_header(fb, title, true, NULL);
    switch (s_view) {
        case V_HOME: render_home(fb); break;
        case V_KOSYNC: render_kosync(fb); break;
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
        case V_BUSY: center_note(fb, AJ_ICON_REFRESH, s_msg, NULL); break;
        case V_LIST: render_list(fb); break;
        case V_DL: render_dl(fb); break;
        case V_SEARCH: render_search(fb); break;
        case V_RESULT:
            center_note(fb, AJ_ICON_INFO, s_msg, NULL);
            if (s_back == V_LIST && s_path[0] && !strcmp(s_msg, "已下载到书架")) {
                pill(fb, AJ_H / 2 + 120, "打开阅读", true);
                pill(fb, AJ_H / 2 + 232, "返回列表", false);
            } else pill(fb, AJ_H / 2 + 120, "好", true);
            break;
    }
    unlock();
}

/* ---- 生命周期 / Lifecycle ---- */

static void sync_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_queue) s_queue = xQueueCreate(4, sizeof(cmd_t));
    for (int i = 0; i < 2; i++) {
        aj_feed_t** f = i ? &s_tmp : &s_feed;
        if (!*f) *f = heap_caps_calloc(1, sizeof(aj_feed_t), MALLOC_CAP_SPIRAM);
        if (*f && !(*f)->items) (*f)->items = heap_caps_calloc(AJ_FEED_MAX, sizeof(aj_feed_item_t), MALLOC_CAP_SPIRAM);
    }
    if (!s_stack) s_stack = heap_caps_calloc(DEPTH_MAX, AJ_FEED_HREF_MAX, MALLOC_CAP_SPIRAM);
    if (!s_find) s_find = heap_caps_calloc(1, AJ_FEED_HREF_MAX, MALLOC_CAP_SPIRAM);
    if (s_find) s_find[0] = 0;
    s_query[0] = 0;
    s_upper = false;
    s_quit = s_cancel = s_notify = false;
    s_net = s_ready = s_flush_once = false;
    s_wait = CMD_NONE;
    s_view = V_HOME;
    s_msg[0] = s_path[0] = 0;
    if (mem_ok()) s_feed->count = 0;
    s_depth = s_page = 0;
    bool configured = false;
    read_pico_transfer_get_saved_wifi(s_ssid, &configured);
}

static void sync_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    s_quit = true;
    s_cancel = true;
    // 等工作任务收尾再关网络，最多 20 秒（一次请求的超时）。/ Wait for the worker before stopping, up to 20 s.
    for (int i = 0; i < 200 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (s_queue) xQueueReset(s_queue);
    if (s_net) ajie_session_end();
    s_net = s_ready = false;
    if (s_notify) { s_notify = false; book_store_notify_changed(); }
    if (!s_task) {
        for (int i = 0; i < 2; i++) {
            aj_feed_t** f = i ? &s_tmp : &s_feed;
            if (*f) free((*f)->items);
            free(*f);
            *f = NULL;
        }
        free(s_stack); s_stack = NULL;
        free(s_find); s_find = NULL;
    }
}

static app_redraw_t sync_tick(app_ctx_t* ctx) {
    if (s_notify) { s_notify = false; book_store_notify_changed(); }
    if (s_net && !s_ready) {
        aj_net_state_t st = ajie_session_poll();
        if (st == AJ_NET_READY) {
            s_ready = true;
            if (!s_task && xTaskCreatePinnedToCore(worker, "ajie_sync", 10240, NULL, 4, &s_task, 1) != pdPASS) {
                s_task = NULL;
                result(V_HOME, "内存不足，无法联网");
                return APP_REDRAW_PAGE;
            }
            if (s_wait != CMD_NONE) { cmd_t c = s_wait; s_wait = CMD_NONE; xQueueSend(s_queue, &c, 0); }
        } else if (st == AJ_NET_FAILED) {
            ajie_session_end();
            s_net = false;
            s_wait = CMD_NONE;
            result(V_HOME, "连不上 Wi-Fi，请检查网络后重试");
            return APP_REDRAW_PAGE;
        }
    } else if (s_net) ajie_session_poll();
    if (s_dirty && !(ctx->touch && ctx->touch->touched)) {
        s_dirty = false;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static int hit_at(uint16_t x, uint16_t y) {
    for (int i = 0; i < s_hit_n; i++) if (ui_rect_hit(s_hit[i], x, y)) return i;
    return -1;
}

static void open_source(aj_src_t src) {
    aj_src_cfg_t* c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
    bool ok = c && ajie_sync_cfg_get(src, c);
    free(c);
    if (!ok) { result(V_HOME, "还没设置地址，请先在传书网页里填写"); return; }
    if (!mem_ok()) { result(V_HOME, err_text(ESP_ERR_NO_MEM)); return; }
    s_src = src;
    s_depth = 0;
    s_feed->count = 0;
    s_feed->title[0] = s_feed->next[0] = s_feed->search[0] = 0;
    s_find[0] = 0;
    run(CMD_LIST);
}

static void go_folder(const char* url) {
    if (s_depth >= DEPTH_MAX) { memmove(s_stack[0], s_stack[1], (size_t)(DEPTH_MAX - 1) * AJ_FEED_HREF_MAX); s_depth--; }
    snprintf(s_stack[s_depth++], AJ_FEED_HREF_MAX, "%s", url);
    run(CMD_LIST);
}

static app_redraw_t list_back(void) {
    if (s_depth > 0) {
        s_depth--;
        // 回到上一层：重读该层（OPDS 的下一页链接也算一层）。/ Back one level and reload it.
        run(CMD_LIST);
        return APP_REDRAW_PAGE;
    }
    s_view = V_HOME;
    return APP_REDRAW_PAGE;
}

static app_redraw_t sync_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    view_t v = s_view;
    if (v == V_LIST && (ev->type == UI_GESTURE_SWIPE_L || ev->type == UI_GESTURE_SWIPE_R)) {
        int pages = (s_feed->count + PER_PAGE - 1) / PER_PAGE;
        if (ev->type == UI_GESTURE_SWIPE_L) {
            if (s_page + 1 < pages) { s_page++; return APP_REDRAW_PAGE; }
            if (s_feed->next[0]) { go_folder(s_feed->next); return APP_REDRAW_PAGE; }
        } else if (s_page > 0) { s_page--; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const uint16_t x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) {
        switch (v) {
            case V_KOSYNC: case V_NO_WIFI: s_view = V_HOME; return APP_REDRAW_PAGE;
            case V_LIST: return list_back();
            case V_DL: s_cancel = true; return APP_REDRAW_NONE;
            case V_SEARCH: s_view = V_LIST; return APP_REDRAW_PAGE;
            case V_RESULT: s_view = s_back; return APP_REDRAW_PAGE;
            case V_BUSY: case V_CONNECT: return APP_REDRAW_NONE;
            default: ctx->request_return = true; return APP_REDRAW_NONE;
        }
    }
    int b = hit_at(x, y);
    switch (v) {
        case V_HOME:
            if (b == 0) { s_view = V_KOSYNC; return APP_REDRAW_PAGE; }
            if (b == 1) open_source(AJ_SRC_OPDS1);
            else if (b == 2) open_source(AJ_SRC_OPDS2);
            else if (b == 3) open_source(AJ_SRC_DAV);
            else if (b == 4) {
                aj_src_cfg_t* c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
                bool ok = c && ajie_sync_cfg_get(AJ_SRC_DAV, c);
                free(c);
                if (ok) run(CMD_BACKUP);
                else result(V_HOME, "还没设置 WebDAV，请先在传书网页里填写");
            } else return APP_REDRAW_NONE;
            return APP_REDRAW_PAGE;
        case V_KOSYNC:
            if (b == 0) ajie_kosync_set_enabled(!ajie_kosync_enabled());
            else if (b == 1) ajie_kosync_set_auto(!ajie_kosync_auto());
            else if (b == 2) ajie_kosync_set_conflict_mode((ajie_kosync_conflict_mode() + 1) % 3);
            else if (b >= 3 && b <= 5) {
                aj_src_cfg_t* c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_SPIRAM);
                bool ok = c && ajie_sync_cfg_get(AJ_SRC_KOSYNC, c);
                free(c);
                if (!ok) { result(V_KOSYNC, "还没填账号，请先在传书网页里填写"); return APP_REDRAW_PAGE; }
                run(b == 3 ? CMD_AUTH : b == 4 ? CMD_REG : CMD_PUSH_ALL);
            } else return APP_REDRAW_NONE;
            return APP_REDRAW_PAGE;
        case V_NO_WIFI:
            if (b == 0) { app_transfer_open_wifi_setup(); ctx->request_app = &app_transfer; }
            return APP_REDRAW_NONE;
        case V_LIST: {
            const int by = FOOT_Y;
            if (y >= by && y < by + 80) {
                int pages = (s_feed->count + PER_PAGE - 1) / PER_PAGE;
                if (can_search() && x >= (AJ_W - FOOT_BW) / 2 && x < (AJ_W + FOOT_BW) / 2) {
                    s_view = V_SEARCH;
                    return APP_REDRAW_PAGE;
                }
                if (x < AJ_W / 2 && s_page > 0) { s_page--; return APP_REDRAW_PAGE; }
                if (x >= AJ_W / 2) {
                    if (s_page + 1 < pages) { s_page++; return APP_REDRAW_PAGE; }
                    if (s_feed->next[0]) { go_folder(s_feed->next); return APP_REDRAW_PAGE; }
                }
                return APP_REDRAW_NONE;
            }
            if (b < 0) return APP_REDRAW_NONE;
            int i = s_page * PER_PAGE + b;
            if (i >= s_feed->count) return APP_REDRAW_NONE;
            if (s_feed->items[i].kind == AJ_FEED_FOLDER) go_folder(s_feed->items[i].href);
            else { s_sel = i; run(CMD_DL); }
            return APP_REDRAW_PAGE;
        }
        case V_DL: if (b == 0) s_cancel = true; return APP_REDRAW_NONE;
        case V_SEARCH: {
            int id = -1;
            for (int i = 0; i <= 44 && id < 0; i++) if (ui_rect_hit(kb_rect(i), x, y)) id = i;
            if (id < 0) return APP_REDRAW_NONE;
            size_t n = strlen(s_query);
            if (id <= 42) {
                if (id < 40 || id == 41) {
                    if (n < QUERY_MAX) { s_query[n] = id == 41 ? ' ' : kb_chars()[id]; s_query[n + 1] = 0; }
                } else if (id == 40) s_upper = !s_upper;
                else if (n) s_query[n - 1] = 0;
                // 局刷：打字只推输入框，切大小写推整块键盘。/ Partial push: the field when typing, the keys on shift.
                sync_render(ctx, ctx->fb);
                s_area = id == 40 ? (EpdRect){ 0, KB_Y - 8, AJ_W, 4 * KB_ROW + KB_KH + 16 }
                                  : (EpdRect){ 0, AJ_BODY_TOP + 20, AJ_W, 124 };
                return APP_REDRAW_AREA;
            }
            if (id == 43) s_view = V_LIST;
            else {
                while (n && s_query[n - 1] == ' ') s_query[--n] = 0;  // 去掉结尾空格 / Trim trailing spaces
                if (!n) return APP_REDRAW_NONE;
                run(CMD_SEARCH);
            }
            return APP_REDRAW_PAGE;
        }
        case V_RESULT:
            if (b == 0 && s_back == V_LIST && s_path[0] && !strcmp(s_msg, "已下载到书架")) {
                if (s_notify) { s_notify = false; book_store_notify_changed(); }
                app_book_open_direct(s_path);
                ctx->request_app = &app_book;
                return APP_REDRAW_NONE;
            }
            if (b >= 0) { s_view = s_back; s_path[0] = 0; return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        default: break;
    }
    return APP_REDRAW_NONE;
}

static EpdRect sync_area(app_ctx_t* ctx) {
    (void)ctx;
    return s_area;
}

const app_desc_t app_ajie_sync = {
    .title = "同步与书源 Sync",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = sync_enter,
    .on_exit = sync_exit,
    .render = sync_render,
    .on_gesture = sync_gesture,
    .on_tick = sync_tick,
    .area_hint = sync_area,
};
