/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 相框：从 TF 卡任意文件夹（默认 photos）或 WebDAV 网盘文件夹（先下载到 /sdcard/.ajie/frame_dav）轮播照片，
 * 间隔 1 / 5 / 15 / 30 / 60 分钟或每天，顺序或随机，铺满或留白，可叠加日期时间小签（每分钟局刷那一小块）。
 * 两次刷新之间 ESP 浅睡（触摸停用，按电源键唤醒并呼出信息条），屏幕本身不耗电。也能设为屏保：锁屏时随机画一张。
 * 思路参考 TRMNL / Inkplate 的电子纸相框（定时唤醒刷一张）和 immich-frame 的随机轮播（只参考思路，代码为自写）。
 *
 * AJie photo frame: cycles photos from any TF folder (default photos) or a WebDAV folder (downloaded first to
 * /sdcard/.ajie/frame_dav) every 1 / 5 / 15 / 30 / 60 minutes or daily, in order or shuffled, filled or
 * fitted, with an optional date-time tag (its small area refreshed each minute). Between refreshes the ESP
 * light-sleeps (touch parked; the power key wakes it and brings up the info bar); the panel holds the image
 * for free. It can also be the screensaver: a random photo at lock. Ideas from TRMNL / Inkplate e-paper
 * frames (timed wake, one refresh) and immich-frame's shuffle (ideas only, code written here).
 *
 * 冻结：render 只画图并记命中区；解码在切换时做。/ Frozen: render paints and records hit areas; decoding happens on switch.
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "ajie_common.h"
#include "ajie_feeds.h"
#include "ajie_httpx.h"
#include "ajie_life.h"
#include "ajie_prefs.h"
#include "ajie_session.h"
#include "ajie_sync_cfg.h"
#include "ajie_ui.h"
#include "app.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_pmu.h"
#include "sleep.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define DAV_DIR AJ_LIFE_DIR "/frame_dav"
#define PHOTO_N 300
#define NAME_LEN 120
#define FOLDER_N 40
#define DAV_PER 8
#define DAV_MAX_DL 40
#define IDLE_SLEEP_MS 15000
#define TAG_H 60

typedef struct {
    uint8_t ver, interval, shuffle, fit, tag, dav, pad[2];
    char dir[100];
} frame_cfg_t;

typedef enum { V_SET = 0, V_FOLDERS, V_DAV, V_SHOW } view_t;
typedef enum { J_NONE = 0, J_CONNECT, J_LIST, J_DOWNLOAD, J_DONE, J_FAIL } job_t;

static const int k_minutes[] = { 1, 5, 15, 30, 60, 1440 };
static const char* const k_interval_names[] = { "1 分钟", "5 分钟", "15 分钟", "30 分钟", "60 分钟", "每天" };
#define INTERVALS 6

static frame_cfg_t s_cfg;
static bool s_cfg_loaded;
static view_t s_view;
static char (*s_names)[NAME_LEN];  // PSRAM 播放表 / PSRAM playlist
static int s_count, s_index;
static uint8_t* s_px;
static uint16_t s_w, s_h;
static int64_t s_next_ms, s_input_ms;
static int s_last_minute = -1;
static bool s_overlay;
static EpdRect s_rows[10], s_btn, s_prev_btn, s_next_btn;
static char s_note[64];
// 文件夹选择 / Folder picker
static char (*s_folders)[NAME_LEN];
static int s_folder_imgs[FOLDER_N], s_nfolders;
// WebDAV
static aj_feed_t* s_feed;  // PSRAM（标题与链接近 1 KB）/ PSRAM (titles and links are nearly 1 KB)
static char (*s_stack)[AJ_FEED_HREF_MAX];
static int s_depth, s_dav_page;
static volatile job_t s_job;
static volatile int s_dl_done, s_dl_total;
static volatile bool s_task_busy;
static esp_err_t s_job_err;

static void* psram(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

/* ---- 设置 / Settings ---- */

static void cfg_load(void) {
    if (s_cfg_loaded) return;
    s_cfg_loaded = true;
    size_t n = sizeof(s_cfg);
    if (!aj_life_nvs_get("frame", &s_cfg, &n) || n != sizeof(s_cfg) || s_cfg.ver != 1) {
        memset(&s_cfg, 0, sizeof(s_cfg));
        s_cfg.ver = 1;
        s_cfg.interval = 1;
        s_cfg.shuffle = 1;
        s_cfg.tag = 1;
        snprintf(s_cfg.dir, sizeof(s_cfg.dir), AJ_SD_ROOT "/photos");
    }
    if (s_cfg.interval >= INTERVALS) s_cfg.interval = 1;
}

static void cfg_save(void) { aj_life_nvs_set("frame", &s_cfg, sizeof(s_cfg)); }

static int count_images(const char* dir) {
    DIR* d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent* e;
    while ((e = readdir(d))) n += aj_is_image_name(e->d_name);
    closedir(d);
    return n;
}

static int name_cmp(const void* a, const void* b) { return strcmp((const char*)a, (const char*)b); }

// 建播放表：随机时洗牌（Fisher–Yates）。/ Build the playlist, shuffled (Fisher–Yates) when random.
static void build_list(void) {
    s_count = 0;
    if (!s_names) s_names = psram(sizeof(*s_names) * PHOTO_N);
    if (!s_names || !aj_life_card()) return;
    DIR* d = opendir(s_cfg.dir);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) && s_count < PHOTO_N)
        if (aj_is_image_name(e->d_name) && strlen(e->d_name) < NAME_LEN) snprintf(s_names[s_count++], NAME_LEN, "%.*s", NAME_LEN - 1, e->d_name);
    closedir(d);
    qsort(s_names, (size_t)s_count, NAME_LEN, name_cmp);
    if (s_cfg.shuffle)
        for (int i = s_count - 1; i > 0; i--) {
            const int j = (int)(esp_random() % (uint32_t)(i + 1));
            char t[NAME_LEN];
            memcpy(t, s_names[i], NAME_LEN);
            memcpy(s_names[i], s_names[j], NAME_LEN);
            memcpy(s_names[j], t, NAME_LEN);
        }
}

static void load_current(void) {
    free(s_px);
    s_px = NULL;
    if (s_index < 0 || s_index >= s_count) return;
    char path[sizeof(s_cfg.dir) + NAME_LEN + 2];
    snprintf(path, sizeof(path), "%s/%s", s_cfg.dir, s_names[s_index]);
    if (!aj_photo_load(path, &s_px, &s_w, &s_h)) s_px = NULL;
}

static const char* leaf(const char* p) {
    const char* s = strrchr(p, '/');
    return s && s[1] ? s + 1 : p;
}

/* ---- 日期小签 / Date tag ---- */

static EpdRect tag_rect(void) {
    int y, mo, d, wd, h, mi;
    char t[48];
    if (!aj_local_time(&y, &mo, &d, &wd, &h, &mi)) return (EpdRect){ 0 };
    snprintf(t, sizeof(t), "%d月%d日 周%s %02d:%02d", mo, d, aj_wday_names[wd], h, mi);
    const int w = aj_text_w(AJ_PX_SMALL, t, true) + 44;
    return (EpdRect){ AJ_W - 24 - w - 6, AJ_H - 24 - TAG_H - 6, w + 6 + 10, TAG_H + 6 + 10 };
}

static void draw_tag(uint8_t* fb) {
    int y, mo, d, wd, h, mi;
    if (!s_cfg.tag || !aj_local_time(&y, &mo, &d, &wd, &h, &mi)) return;
    char t[48];
    snprintf(t, sizeof(t), "%d月%d日 周%s %02d:%02d", mo, d, aj_wday_names[wd], h, mi);
    const int w = aj_text_w(AJ_PX_SMALL, t, true) + 44, x = AJ_W - 24 - w - 6, ty = AJ_H - 24 - TAG_H - 6;
    // 白边 + 黑底 + 实心投影，和屏保的小签一致。/ White edge, black fill and solid shadow, like the saver tag.
    aj_fill(fb, (EpdRect){ x - 5, ty - 5, w + 16, TAG_H + 16 }, AJ_WHITE);
    aj_fill(fb, (EpdRect){ x + 6, ty + 6, w, TAG_H }, AJ_INK);
    aj_fill(fb, (EpdRect){ x, ty, w, TAG_H }, AJ_WHITE);
    aj_fill(fb, (EpdRect){ x + 3, ty + 3, w - 6, TAG_H - 6 }, AJ_INK);
    aj_text_t(fb, x + 22, ty + (TAG_H - AJ_PX_SMALL) / 2 - 3, AJ_PX_SMALL, t, true, 15, 0);
    s_last_minute = h * 60 + mi;
}

/* ---- 绘制 / Drawing ---- */

static void render_set(uint8_t* fb) {
    aj_header(fb, "相框", true, NULL);
    char v[64];
    int y = AJ_BODY_TOP;
    snprintf(v, sizeof(v), "%.60s", s_cfg.dav ? "网盘相册" : leaf(s_cfg.dir));
    y = aj_list_row(fb, y, AJ_ICON_PHOTO, "文件夹", v, true, false, &s_rows[0]);
    ajie_sync_cfg_label(AJ_SRC_DAV, v, sizeof(v));
    y = aj_list_row(fb, y, AJ_ICON_WIFI, "从网盘选择", v, true, false, &s_rows[1]);
    y = aj_list_row(fb, y, AJ_ICON_TIMER, "换图间隔", k_interval_names[s_cfg.interval], false, false, &s_rows[2]);
    y = aj_list_row(fb, y, AJ_ICON_REFRESH, "顺序", s_cfg.shuffle ? "随机" : "按文件名", false, false, &s_rows[3]);
    y = aj_list_row(fb, y, AJ_ICON_SCREENSAVER, "画面", s_cfg.fit ? "留白" : "铺满", false, false, &s_rows[4]);
    y = aj_list_row(fb, y, AJ_ICON_CLOCK, "日期时间小签", NULL, false, false, &s_rows[5]);
    aj_switch(fb, AJ_W - AJ_MARGIN, s_rows[5].y + AJ_ROW_H / 2, s_cfg.tag);
    y = aj_list_row(fb, y, AJ_ICON_LOCK, "设为屏保", NULL, false, true, &s_rows[6]);
    aj_switch(fb, AJ_W - AJ_MARGIN, s_rows[6].y + AJ_ROW_H / 2, ajie_prefs_saver() == AJ_SAVER_FRAME);
    char b[40];
    if (!aj_life_card()) snprintf(b, sizeof(b), "没有 TF 卡");
    else snprintf(b, sizeof(b), "开始播放（%d 张）", count_images(s_cfg.dir));
    s_btn = (EpdRect){ AJ_MARGIN, y + 40, AJ_W - 2 * AJ_MARGIN, 110 };
    aj_button(fb, s_btn, b, true);
    aj_text_center_t(fb, AJ_W / 2, s_btn.y + s_btn.height + 30, AJ_PX_TINY, "播放时按电源键唤醒，轻点呼出菜单", false, AJ_T_INK, 15);
    if (s_note[0]) ajie_toast_draw(fb, s_note);
}

static void scan_folders(void) {
    s_nfolders = 0;
    if (!s_folders) s_folders = psram(sizeof(*s_folders) * FOLDER_N);
    if (!s_folders || !aj_life_card()) return;
    // 根目录下一层，加上 photos 里的子文件夹。/ One level under the root, plus subfolders of photos.
    static const char* const roots[] = { AJ_SD_ROOT, AJ_SD_ROOT "/photos" };
    for (int r = 0; r < 2; r++) {
        if (r == 1 && s_nfolders < FOLDER_N) {
            snprintf(s_folders[s_nfolders], NAME_LEN, AJ_SD_ROOT "/photos");
            if ((s_folder_imgs[s_nfolders] = count_images(s_folders[s_nfolders])) >= 0) {
                bool dup = false;
                for (int i = 0; i < s_nfolders; i++) dup |= !strcmp(s_folders[i], s_folders[s_nfolders]);
                if (!dup) s_nfolders++;
            }
        }
        DIR* d = opendir(roots[r]);
        if (!d) continue;
        struct dirent* e;
        while ((e = readdir(d)) && s_nfolders < FOLDER_N) {
            if (e->d_name[0] == '.' || strlen(roots[r]) + strlen(e->d_name) + 2 >= NAME_LEN) continue;
            char p[NAME_LEN + 260];  // 上面的长度判断保证放得下 / the length test above keeps it within NAME_LEN
            snprintf(p, sizeof(p), "%s/%s", roots[r], e->d_name);
            struct stat st;
            if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            const int n = count_images(p);
            if (!n) continue;
            bool dup = false;
            for (int i = 0; i < s_nfolders; i++) dup |= !strcmp(s_folders[i], p);
            if (dup) continue;
            snprintf(s_folders[s_nfolders], NAME_LEN, "%.*s", NAME_LEN - 1, p);
            s_folder_imgs[s_nfolders++] = n;
        }
        closedir(d);
    }
}

static void render_folders(uint8_t* fb) {
    aj_header(fb, "选择文件夹", true, NULL);
    int y = AJ_BODY_TOP;
    if (!s_nfolders) aj_text_center_t(fb, AJ_W / 2, y + 120, AJ_PX_BODY, "TF 卡里没有放图片的文件夹", false, AJ_T_INK, 15);
    for (int i = 0; i < s_nfolders && i < 10; i++) {
        char v[16];
        snprintf(v, sizeof(v), "%d 张", s_folder_imgs[i]);
        const char* name = s_folders[i] + strlen(AJ_SD_ROOT);
        y = aj_list_row(fb, y, AJ_ICON_STORAGE, name[0] ? name : "/", v, false, i == s_nfolders - 1 || i == 9, &s_rows[i]);
        if (!strcmp(s_folders[i], s_cfg.dir) && !s_cfg.dav) aj_fill(fb, (EpdRect){ 0, s_rows[i].y + 16, 10, AJ_ROW_H - 32 }, AJ_INK);
    }
}

static void render_dav(uint8_t* fb) {
    aj_header(fb, "网盘相册", true, NULL);
    const char* st = NULL;
    char t[64];
    switch (s_job) {
        case J_CONNECT: st = "正在连接 Wi-Fi…"; break;
        case J_LIST: st = "正在读取文件夹…"; break;
        case J_DOWNLOAD: snprintf(t, sizeof(t), "正在下载 %d / %d", s_dl_done, s_dl_total); st = t; break;
        case J_FAIL:
            st = s_job_err == ESP_ERR_NOT_SUPPORTED ? "还没设置 WebDAV（传书网页「同步」）" :
                 s_job_err == ESP_ERR_INVALID_STATE ? "WebDAV 账号或密码不对" : "网盘连接失败";
            break;
        default: break;
    }
    int y = AJ_BODY_TOP + 6;
    if (st) { aj_text_t(fb, AJ_MARGIN, y, AJ_PX_SMALL, st, true, AJ_T_INK, 15); y += 50; }
    for (int i = 0; i < 10; i++) s_rows[i] = (EpdRect){ 0 };
    if ((s_job != J_DONE && s_job != J_NONE) || !s_feed) return;
    int imgs = 0, folders = 0;
    for (int i = 0; i < s_feed->count; i++) { if (s_feed->items[i].kind == AJ_FEED_FOLDER) folders++; else imgs++; }
    snprintf(t, sizeof(t), "%.40s · %d 张", s_feed->title[0] ? s_feed->title : "WebDAV", imgs);
    aj_text_fit_t(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, AJ_PX_SMALL, t, true, AJ_T_INK, 15);
    y += 46;
    int row = 0;
    if (s_depth > 0) y = aj_list_row(fb, y, AJ_ICON_BACK, "上一级", NULL, false, false, &s_rows[row++]);
    const int first = s_dav_page * DAV_PER;
    for (int i = first; i < folders && i < first + DAV_PER; i++)
        y = aj_list_row(fb, y, AJ_ICON_STORAGE, s_feed->items[i].title, NULL, true, false, &s_rows[row++]);
    if (folders > DAV_PER) aj_dots(fb, AJ_W / 2, y + 20, (folders + DAV_PER - 1) / DAV_PER, s_dav_page);
    s_btn = (EpdRect){ 0 };
    if (imgs) {
        snprintf(t, sizeof(t), "用这个文件夹（%d 张）", imgs > DAV_MAX_DL ? DAV_MAX_DL : imgs);
        s_btn = (EpdRect){ AJ_MARGIN, AJ_H - 140, AJ_W - 2 * AJ_MARGIN, 104 };
        aj_button(fb, s_btn, t, true);
    }
}

static void render_show(uint8_t* fb) {
    if (s_px) aj_photo_blit(fb, (EpdRect){ 0, 0, AJ_W, AJ_H }, s_px, s_w, s_h, !s_cfg.fit);
    else aj_text_center_t(fb, AJ_W / 2, AJ_H / 2 - 20, AJ_PX_BODY, s_count ? "这张图片打不开" : "文件夹里没有图片", false, AJ_T_INK, 15);
    if (!s_overlay) { draw_tag(fb); return; }
    EpdRect bar = { AJ_MARGIN, AJ_H - 170, AJ_W - 2 * AJ_MARGIN, 130 };
    aj_card(fb, bar);
    s_rows[0] = (EpdRect){ bar.x, bar.y, 120, bar.height };
    aj_icon(fb, bar.x + 26, bar.y + 40, AJ_ICON_BACK, 40, AJ_INK, AJ_WHITE);
    s_prev_btn = (EpdRect){ bar.x + 110, bar.y + 22, 140, 80 };
    s_next_btn = (EpdRect){ bar.x + 266, bar.y + 22, 140, 80 };
    aj_button(fb, s_prev_btn, "上一张", false);
    aj_button(fb, s_next_btn, "下一张", false);
    char pos[24];
    snprintf(pos, sizeof(pos), "%d / %d", s_count ? s_index + 1 : 0, s_count);
    aj_text_right_t(fb, bar.x + bar.width - 30, bar.y + 30, AJ_PX_SMALL, pos, true, AJ_T_INK, 15);
    aj_text_right_t(fb, bar.x + bar.width - 30, bar.y + 70, AJ_PX_TINY, k_interval_names[s_cfg.interval], false, AJ_T_INK, 15);
}

static void frame_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    cfg_load();
    ui_clear_page(fb);
    if (s_view == V_SHOW) { render_show(fb); return; }
    aj_status_bar(fb, true);
    if (s_view == V_FOLDERS) render_folders(fb);
    else if (s_view == V_DAV) render_dav(fb);
    else render_set(fb);
}

/* ---- WebDAV 任务 / WebDAV worker ---- */

static void safe_leaf(const char* in, char* out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < cap; i++) out[o++] = strchr("/\\:*?\"<>|", in[i]) ? '_' : in[i];
    out[o] = 0;
}

static void clear_cache(void) {
    DIR* d = opendir(DAV_DIR);
    if (!d) return;
    struct dirent* e;
    char p[256 + 80];  // 缓存目录 + 最长 255 的文件名 / cache folder + a name up to 255
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' && (!e->d_name[1] || e->d_name[1] == '.')) continue;
        snprintf(p, sizeof(p), DAV_DIR "/%s", e->d_name);
        unlink(p);
    }
    closedir(d);
}

static void dav_task(void* arg) {
    (void)arg;
    if (s_job == J_LIST) {
        s_job_err = ajie_feed_list_images(s_depth ? s_stack[s_depth] : NULL, s_feed);
        s_job = s_job_err == ESP_OK ? J_DONE : J_FAIL;
    } else if (s_job == J_DOWNLOAD) {
        aj_src_cfg_t* c = malloc(sizeof(*c));
        int ok = 0;
        if (c && ajie_sync_cfg_get(AJ_SRC_DAV, c)) {
            mkdir(AJ_LIFE_DIR, 0775);
            mkdir(DAV_DIR, 0775);
            clear_cache();
            for (int i = 0; i < s_feed->count && s_dl_done < s_dl_total; i++) {
                const aj_feed_item_t* it = &s_feed->items[i];
                if (it->kind != AJ_FEED_IMAGE || it->size > 2u * 1024u * 1024u) continue;
                char name[AJ_FEED_TITLE_MAX], path[AJ_FEED_TITLE_MAX + 40];
                safe_leaf(it->title, name, sizeof(name));
                snprintf(path, sizeof(path), DAV_DIR "/%s", name);
                FILE* f = fopen(path, "wb");
                if (!f) break;
                const char* hdr[] = { "Accept", "*/*", NULL };
                ajx_req_t q = { .method = "GET", .url = it->href, .user = c->user, .pass = c->pass, .headers = hdr,
                                .sink = f, .sink_limit = 2u * 1024u * 1024u, .timeout_ms = 20000 };
                ajx_resp_t r = {0};
                const esp_err_t err = ajx_request(&q, &r);
                const bool good = fclose(f) == 0 && err == ESP_OK && r.status >= 200 && r.status < 300;
                ajx_resp_free(&r);
                if (good) ok++;
                else unlink(path);
                s_dl_done++;
            }
        }
        if (c) { memset(c, 0, sizeof(*c)); free(c); }
        s_job_err = ok ? ESP_OK : ESP_FAIL;
        if (ok) {
            s_cfg.dav = 1;
            snprintf(s_cfg.dir, sizeof(s_cfg.dir), DAV_DIR);
            cfg_save();
            snprintf(s_note, sizeof(s_note), "已从网盘取回 %d 张", ok);
        }
        s_job = ok ? J_NONE : J_FAIL;
    }
    s_task_busy = false;
    vTaskDelete(NULL);
}

static void dav_kick(job_t job) {
    if (s_task_busy) return;
    s_job = job;
    s_task_busy = true;
    if (xTaskCreate(dav_task, "ajie_frame", 8192, NULL, 3, NULL) != pdPASS) { s_task_busy = false; s_job = J_FAIL; }
}

static void dav_leave(void) {
    for (int i = 0; i < 300 && s_task_busy; i++) vTaskDelay(pdMS_TO_TICKS(100));
    ajie_session_end();
    s_job = J_NONE;
}

static void dav_open(void) {
    if (!s_feed) s_feed = psram(sizeof(*s_feed));
    if (s_feed && !s_feed->items) s_feed->items = psram(sizeof(aj_feed_item_t) * AJ_FEED_MAX);
    if (!s_stack) s_stack = psram(sizeof(*s_stack) * 8);
    s_depth = 0;
    s_dav_page = 0;
    if (!s_feed || !s_feed->items || !s_stack) { s_job = J_FAIL; s_job_err = ESP_ERR_NO_MEM; return; }
    s_feed->count = 0;
    const aj_net_state_t n = ajie_session_begin();
    s_job = n == AJ_NET_FAILED || n == AJ_NET_NO_WIFI ? J_FAIL : J_CONNECT;
    s_job_err = ESP_FAIL;
}

/* ---- 播放 / Slideshow ---- */

static void schedule(app_ctx_t* ctx) { s_next_ms = ctx->now_ms + (int64_t)k_minutes[s_cfg.interval] * 60000; }

static void show_start(app_ctx_t* ctx) {
    build_list();
    s_index = 0;
    load_current();
    s_overlay = false;
    s_input_ms = ctx->now_ms;
    s_last_minute = -1;
    schedule(ctx);
    s_view = V_SHOW;
}

static app_redraw_t step(app_ctx_t* ctx, int d) {
    if (!s_count) return APP_REDRAW_NONE;
    s_index = (s_index + d + s_count) % s_count;
    load_current();
    schedule(ctx);
    return APP_REDRAW_CLEAN;
}

static app_redraw_t frame_tick(app_ctx_t* ctx) {
    if (s_view == V_DAV) {
        if (s_job == J_CONNECT) {
            const aj_net_state_t n = ajie_session_poll();
            if (n == AJ_NET_FAILED) { s_job = J_FAIL; return APP_REDRAW_PAGE; }
            if (n == AJ_NET_READY) { dav_kick(J_LIST); return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        }
        static job_t s_seen = J_NONE;
        static int s_seen_dl = -1;
        // 后台任务状态变了就重画。/ Repaint when the worker's state changes.
        if (s_job != s_seen || s_dl_done != s_seen_dl) {
            const bool finished = s_seen == J_DOWNLOAD && s_job == J_NONE;
            s_seen = s_job;
            s_seen_dl = s_dl_done;
            if (finished) { dav_leave(); s_view = V_SET; }
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    if (s_view != V_SHOW) return APP_REDRAW_NONE;
    if (ctx->touch && ctx->touch->touched) { s_input_ms = ctx->now_ms; return APP_REDRAW_NONE; }
    if (ctx->now_ms >= s_next_ms) { s_overlay = false; return step(ctx, 1); }
    int y, mo, d, wd, h, mi;
    const bool dated = aj_local_time(&y, &mo, &d, &wd, &h, &mi);
    if (s_cfg.tag && !s_overlay && dated && h * 60 + mi != s_last_minute) {
        render_show(ctx->fb);
        return APP_REDRAW_AREA;
    }
    // 空闲后浅睡到下一件事：换图或小签换分钟。/ After idling, light-sleep until the next event: a switch or a tag minute.
    if (s_overlay ? ctx->now_ms - s_input_ms < 60000 : ctx->now_ms - s_input_ms < IDLE_SLEEP_MS) return APP_REDRAW_NONE;
    int64_t until = s_next_ms - ctx->now_ms;
    if (s_cfg.tag && dated) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        const int64_t to_min = tv.tv_sec > 1700000000 ? (60 - (int64_t)(tv.tv_sec % 60)) * 1000 + 300 : 60000;
        if (to_min < until) until = to_min;
    }
    if (until < 3000) return APP_REDRAW_NONE;
    if (s_overlay) { s_overlay = false; return APP_REDRAW_PAGE; }  // 先收起菜单再睡 / Hide the bar before sleeping
    // 复用信息屏的定时浅睡（提醒更早会先醒）；先断面板高压轨。醒来清掉按键事件，免得接着锁屏。
    // Reuse the info-screen timed light sleep (an earlier reminder wakes first); drop the panel rails first.
    // Drain key events afterwards so the wake does not also lock.
    rails_idle_check(INT64_MAX);
    app_light_sleep_set_timer(until);
    const app_wake_source_t w = app_light_sleep_wait(ctx->acc);
    read_pico_pmu_drain_events();
    if (w == APP_WAKE_KEY || w == APP_WAKE_PICKUP) {
        s_overlay = true;
        s_input_ms = esp_timer_get_time() / 1000;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static EpdRect frame_area(app_ctx_t* ctx) {
    (void)ctx;
    EpdRect r = tag_rect();
    // 时间宽度会变，左边多留一些。/ The text width varies; leave extra room on the left.
    r.x -= 60;
    r.width += 60;
    if (r.x < 0) { r.width += r.x; r.x = 0; }
    return r;
}

static bool frame_present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA) return false;
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_WAVEFORM, MODE_GL16, frame_area(ctx)));
    return true;
}

/* ---- 输入 / Input ---- */

static app_redraw_t set_tap(app_ctx_t* ctx, int x, int y) {
    s_note[0] = 0;
    for (int i = 0; i < 7; i++) {
        if (!ui_rect_hit(s_rows[i], x, y)) continue;
        switch (i) {
            case 0: scan_folders(); s_view = V_FOLDERS; break;
            case 1: s_view = V_DAV; dav_open(); break;
            case 2: s_cfg.interval = (uint8_t)((s_cfg.interval + 1) % INTERVALS); cfg_save(); break;
            case 3: s_cfg.shuffle = !s_cfg.shuffle; cfg_save(); break;
            case 4: s_cfg.fit = !s_cfg.fit; cfg_save(); break;
            case 5: s_cfg.tag = !s_cfg.tag; cfg_save(); break;
            case 6: ajie_prefs_set_saver(ajie_prefs_saver() == AJ_SAVER_FRAME ? AJ_SAVER_COVER : AJ_SAVER_FRAME); break;
            default: break;
        }
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(s_btn, x, y) && aj_life_card()) { show_start(ctx); return APP_REDRAW_CLEAN; }
    return APP_REDRAW_NONE;
}

static app_redraw_t dav_tap(int x, int y) {
    if ((s_job != J_DONE && s_job != J_NONE) || !s_feed) return APP_REDRAW_NONE;
    if (s_btn.width && ui_rect_hit(s_btn, x, y)) {
        int imgs = 0;
        for (int i = 0; i < s_feed->count; i++) imgs += s_feed->items[i].kind == AJ_FEED_IMAGE;
        s_dl_done = 0;
        s_dl_total = imgs > DAV_MAX_DL ? DAV_MAX_DL : imgs;
        dav_kick(J_DOWNLOAD);
        return APP_REDRAW_PAGE;
    }
    int folders = 0;
    for (int i = 0; i < s_feed->count; i++) folders += s_feed->items[i].kind == AJ_FEED_FOLDER;
    int row = 0;
    if (s_depth > 0) {
        if (ui_rect_hit(s_rows[row++], x, y)) { s_depth--; s_dav_page = 0; dav_kick(J_LIST); return APP_REDRAW_PAGE; }
    }
    const int first = s_dav_page * DAV_PER;
    for (int i = first; i < folders && i < first + DAV_PER; i++, row++) {
        if (!ui_rect_hit(s_rows[row], x, y) || s_depth >= 7) continue;
        snprintf(s_stack[++s_depth], AJ_FEED_HREF_MAX, "%s", s_feed->items[i].href);
        s_dav_page = 0;
        dav_kick(J_LIST);
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t frame_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    s_input_ms = ctx->now_ms;
    const int x = ev->x0, y = ev->y0;
    if (s_view == V_SHOW) {
        if (ev->type == UI_GESTURE_SWIPE_L) return step(ctx, 1);
        if (ev->type == UI_GESTURE_SWIPE_R) return step(ctx, -1);
        if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
        if (s_overlay) {
            if (ui_rect_hit(s_rows[0], x, y)) { s_view = V_SET; free(s_px); s_px = NULL; return APP_REDRAW_FULL; }
            if (ui_rect_hit(s_prev_btn, x, y)) return step(ctx, -1);
            if (ui_rect_hit(s_next_btn, x, y)) return step(ctx, 1);
        }
        s_overlay = !s_overlay;
        return APP_REDRAW_PAGE;
    }
    if (s_view == V_DAV && s_feed && (ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_D)) {
        int folders = 0;
        for (int i = 0; i < s_feed->count; i++) folders += s_feed->items[i].kind == AJ_FEED_FOLDER;
        if (ev->type == UI_GESTURE_SWIPE_U && (s_dav_page + 1) * DAV_PER < folders) s_dav_page++;
        else if (ev->type == UI_GESTURE_SWIPE_D && s_dav_page > 0) s_dav_page--;
        return APP_REDRAW_PAGE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) {
        if (s_view == V_SET) { ctx->request_return = true; return APP_REDRAW_NONE; }
        if (s_view == V_DAV) dav_leave();
        s_view = V_SET;
        return APP_REDRAW_PAGE;
    }
    if (s_view == V_SET) return set_tap(ctx, x, y);
    if (s_view == V_DAV) return dav_tap(x, y);
    for (int i = 0; i < s_nfolders && i < 10; i++)
        if (ui_rect_hit(s_rows[i], x, y)) {
            snprintf(s_cfg.dir, sizeof(s_cfg.dir), "%s", s_folders[i]);
            s_cfg.dav = 0;
            cfg_save();
            s_view = V_SET;
            return APP_REDRAW_PAGE;
        }
    return APP_REDRAW_NONE;
}

static void frame_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    cfg_load();
    s_view = V_SET;
    s_note[0] = 0;
}

static void frame_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    if (s_view == V_DAV || s_task_busy) dav_leave();
    free(s_px);
    s_px = NULL;
    s_view = V_SET;
}

static void frame_media_lost(app_ctx_t* ctx) {
    (void)ctx;
    for (int i = 0; i < 300 && s_task_busy; i++) vTaskDelay(pdMS_TO_TICKS(100));
    free(s_px);
    s_px = NULL;
    s_count = 0;
    s_view = V_SET;
}

const app_desc_t app_ajie_frame = {
    .title = "相框 Photo frame",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = frame_enter,
    .on_exit = frame_exit,
    .on_media_lost = frame_media_lost,
    .render = frame_render,
    .on_gesture = frame_gesture,
    .on_tick = frame_tick,
    .area_hint = frame_area,
    .present = frame_present,
};

/* ---- 屏保 / Screensaver ---- */

bool ajie_frame_saver_draw(uint8_t* fb) {
    cfg_load();
    if (!aj_life_card()) return false;
    const int n = count_images(s_cfg.dir);
    if (!n) return false;
    // 换图方式：随机 / 顺序（每次休眠前进一张，记在 NVS）/ 固定（总是下标对应的那张）。
    // Pick mode: random / in order (advances at each sleep, kept in NVS) / fixed (always the stored index).
    const int mode = ajie_prefs_frame_mode();
    int pick;
    if (mode == 0) pick = (int)(esp_random() % (uint32_t)n);
    else {
        pick = ajie_prefs_frame_index() % n;
        if (mode == 1) ajie_prefs_set_frame_index((pick + 1) % n);
    }
    DIR* d = opendir(s_cfg.dir);
    if (!d) return false;
    char path[sizeof(s_cfg.dir) + 256 + 2] = "";  // 目录 + 最长 255 的文件名 / folder + a name up to 255
    struct dirent* e;
    while ((e = readdir(d)))
        if (aj_is_image_name(e->d_name) && pick-- == 0) { snprintf(path, sizeof(path), "%s/%s", s_cfg.dir, e->d_name); break; }
    closedir(d);
    uint8_t* px = NULL;
    uint16_t w, h;
    if (!path[0] || !aj_photo_load(path, &px, &w, &h)) return false;
    ui_clear_page(fb);
    {   // 比例差太多时不裁剪，改完整显示。/ Do not crop when the shape differs a lot; show it whole.
        const double sa = (double)AJ_W / (double)AJ_H, ia = (double)w / (double)h;
        const double kept = ia > sa ? sa / ia : ia / sa;
        const bool crop_ok = (1.0 - kept) <= 0.12;
        aj_photo_blit(fb, (EpdRect){ 0, 0, AJ_W, AJ_H }, px, w, h, !s_cfg.fit && crop_ok);
    }
    free(px);
    // 铺满：整屏只有图片，没有任何标签。叠加：只在底边贴一行小字日期时间，白底刚好包住这一行。
    // Fill: the picture alone, no tag. Overlay: one small date/time line flush with the bottom edge on a tight white strip.
    if (ajie_prefs_frame_style() >= 1) {
        int y, mo, dd, wd, hh, mi;
        if (aj_local_time(&y, &mo, &dd, &wd, &hh, &mi)) {
            char t[48];
            // 样式 2 只写日期，不写时间（屏保是定格画面，时间会过时）。/ Style 2 shows the date only; the saver is a frozen frame so a time would go stale.
            if (ajie_prefs_frame_style() == 2) snprintf(t, sizeof(t), "%d月%d日 周%s", mo, dd, aj_wday_names[wd]);
            else snprintf(t, sizeof(t), "%d月%d日 周%s  %02d:%02d", mo, dd, aj_wday_names[wd], hh, mi);
            const int px = 28, w = aj_text_w(px, t, true) + 32;
            aj_fill(fb, (EpdRect){ 0, AJ_H - px - 22, w, px + 22 }, AJ_WHITE);
            aj_text_t(fb, 16, AJ_H - px - 14, px, t, true, AJ_T_INK, 15);
        }
    }
    return true;
}
