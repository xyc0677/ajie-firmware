/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 学习工具共用代码，见 ajie_study.h。/ AJie study tools shared code; see ajie_study.h.
 */
#include "ajie_study.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ajie_net.h"
#include "ajie_session.h"
#include "ajie_ui.h"
#include "ajie_words.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_sd.h"
#include "ui_kit.h"

static const char* TAG = "ajie_study";

#define PRG_MAGIC 0x50534A41u  // "AJSP"

/* ---- 内存与文件 / Memory and files ---- */

void* ajs_alloc(size_t n) {
    void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}

char* ajs_read_file(const char* path, size_t max, size_t* len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    char* buf = NULL;
    size_t n = 0;
    if (fseek(f, 0, SEEK_END) == 0) {
        const long sz = ftell(f);
        if (sz >= 0 && (size_t)sz <= max && fseek(f, 0, SEEK_SET) == 0) {
            buf = ajs_alloc((size_t)sz + 1);
            if (buf) {
                n = fread(buf, 1, (size_t)sz, f);
                buf[n] = 0;
            }
        }
    }
    fclose(f);
    if (len) *len = n;
    return buf;
}

bool ajs_file_exists(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && st.st_size > 0;
}

void ajs_mkdirs(const char* path) {
    char p[160];
    snprintf(p, sizeof(p), "%s", path);
    for (char* s = p + 1; *s; s++) {
        if (*s != '/') continue;
        *s = 0;
        mkdir(p, 0775);
        *s = '/';
    }
    mkdir(p, 0775);
}

/* ---- UTF-8 ---- */

int ajs_u8_next(const char** p) {
    const unsigned char* s = (const unsigned char*)*p;
    int c = s[0], n = 1;
    if (c >= 0xF0 && s[1] && s[2] && s[3]) { c = ((s[0] & 7) << 18) | ((s[1] & 63) << 12) | ((s[2] & 63) << 6) | (s[3] & 63); n = 4; }
    else if (c >= 0xE0 && s[1] && s[2]) { c = ((s[0] & 15) << 12) | ((s[1] & 63) << 6) | (s[2] & 63); n = 3; }
    else if (c >= 0xC0 && s[1]) { c = ((s[0] & 31) << 6) | (s[1] & 63); n = 2; }
    else if (c >= 0x80) c = 0xFFFD;
    *p += n;
    return c;
}

int ajs_u8_put(char* out, int c) {
    if (c < 0x80) { out[0] = (char)c; out[1] = 0; return 1; }
    if (c < 0x800) { out[0] = (char)(0xC0 | (c >> 6)); out[1] = (char)(0x80 | (c & 63)); out[2] = 0; return 2; }
    if (c < 0x10000) {
        out[0] = (char)(0xE0 | (c >> 12)); out[1] = (char)(0x80 | ((c >> 6) & 63)); out[2] = (char)(0x80 | (c & 63)); out[3] = 0;
        return 3;
    }
    out[0] = (char)(0xF0 | (c >> 18)); out[1] = (char)(0x80 | ((c >> 12) & 63));
    out[2] = (char)(0x80 | ((c >> 6) & 63)); out[3] = (char)(0x80 | (c & 63)); out[4] = 0;
    return 4;
}

int ajs_u8_count(const char* s) {
    int n = 0;
    while (*s) { ajs_u8_next(&s); n++; }
    return n;
}

bool ajs_is_hanzi(int c) {
    return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x3134F);
}

/* ---- SM-2 ---- */

// 与 main/ajie_words.c 同一整数实现：EF×100，最低 130；q<3 从头来；间隔 1、6，之后 × EF。
// Same integers as main/ajie_words.c: EF*100, floor 130; q<3 restarts; intervals 1, 6, then times EF.
void ajs_sm2(ajs_rec_t* r, int q, int today) {
    int ef = r->st ? r->ef + 100 : 250;
    int reps = r->st & 0x7F;
    int ivl = r->ivl;
    if (q < 3) {
        reps = 0;
        ivl = 1;
    } else {
        reps++;
        if (reps == 1) ivl = 1;
        else if (reps == 2) ivl = 6;
        else ivl = (ivl * ef + 99) / 100;
        ef += 10 - (5 - q) * (8 + (5 - q) * 2);
        if (ef < 130) ef = 130;
        if (ef > 300) ef = 300;
    }
    if (ivl < 1) ivl = 1;
    if (ivl > 3650) ivl = 3650;
    int due = today + ivl;
    if (due > 65535) due = 65535;
    r->ef = (uint8_t)(ef - 100);
    r->st = (uint8_t)(0x80 | (reps > 127 ? 127 : reps));
    r->ivl = (uint16_t)ivl;
    r->due = (uint16_t)due;
}

uint16_t ajs_hash(const char* s, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n && s[i]; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
    return (uint16_t)(h ^ (h >> 16));
}

bool ajs_prg_load(const char* path, ajs_prg_head_t* head, ajs_rec_t* recs, int n, const uint16_t* hashes) {
    memset(recs, 0, (size_t)n * sizeof(ajs_rec_t));
    memset(head, 0, sizeof(*head));
    bool dirty = true;
    FILE* f = fopen(path, "rb");
    if (f) {
        ajs_prg_head_t h;
        if (fread(&h, 1, sizeof(h), f) == sizeof(h) && h.magic == PRG_MAGIC && h.rec_size == sizeof(ajs_rec_t)) {
            *head = h;
            const int k = (int)h.count < n ? (int)h.count : n;
            const size_t got = fread(recs, sizeof(ajs_rec_t), (size_t)k, f);
            dirty = (int)h.count != n || got != (size_t)k;
        }
        fclose(f);
    }
    head->magic = PRG_MAGIC;
    head->ver = 1;
    head->rec_size = sizeof(ajs_rec_t);
    head->count = (uint32_t)n;
    if (head->new_per_day < 1 || head->new_per_day > 20) head->new_per_day = 2;
    for (int i = 0; i < n; i++) {
        // 条目变了（选集更新）就当新条目。/ A changed item (updated anthology) becomes new.
        if (recs[i].st && recs[i].hash != hashes[i]) { memset(&recs[i], 0, sizeof(ajs_rec_t)); dirty = true; }
        if (!recs[i].st) recs[i].hash = hashes[i];
    }
    return dirty;
}

bool ajs_prg_save(const char* path, const ajs_prg_head_t* head, const ajs_rec_t* recs, int n) {
    char dir[160];
    snprintf(dir, sizeof(dir), "%s", path);
    char* slash = strrchr(dir, '/');
    if (slash) { *slash = 0; ajs_mkdirs(dir); }
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(head, 1, sizeof(*head), f) == sizeof(*head) && fwrite(recs, sizeof(ajs_rec_t), (size_t)n, f) == (size_t)n;
    ok = fclose(f) == 0 && ok;
    return ok;
}

void ajs_prg_save_one(const char* path, const ajs_prg_head_t* head, const ajs_rec_t* recs, int n, int idx) {
    FILE* f = fopen(path, "r+b");
    if (!f) { ajs_prg_save(path, head, recs, n); return; }
    bool ok = fwrite(head, 1, sizeof(*head), f) == sizeof(*head);
    ok = ok && fseek(f, (long)(sizeof(*head) + (size_t)idx * sizeof(ajs_rec_t)), SEEK_SET) == 0;
    ok = ok && fwrite(&recs[idx], sizeof(ajs_rec_t), 1, f) == 1;
    if (fclose(f) != 0 || !ok) ESP_LOGW(TAG, "progress write failed");
}

void ajs_prg_roll(ajs_prg_head_t* head, int today) {
    if (head->day != today) {
        head->day = (uint16_t)today;
        head->new_today = 0;
        head->rev_today = 0;
    }
}

void ajs_prg_count(ajs_prg_head_t* head, bool is_new, int today) {
    ajs_prg_roll(head, today);
    if (head->last_day != today) {
        head->streak = head->last_day + 1 == today ? (uint16_t)(head->streak + 1) : 1;
        head->last_day = (uint16_t)today;
    }
    if (is_new) head->new_today++;
    else head->rev_today++;
}

int ajs_today(void) { return ajw_today(); }

/* ---- 命中区 / Hit areas ---- */

typedef struct { EpdRect r; int16_t id; } hit_t;
#define HITS 112
static hit_t* s_hits;  ///< PSRAM
static int s_hit_n;

void ajs_hits_init(void) {
    if (!s_hits) s_hits = ajs_alloc(HITS * sizeof(hit_t));
    s_hit_n = 0;
}
void ajs_hits_free(void) { free(s_hits); s_hits = NULL; s_hit_n = 0; }
void ajs_hits_reset(void) { s_hit_n = 0; }
void ajs_hit(EpdRect r, int id) {
    if (s_hits && s_hit_n < HITS) s_hits[s_hit_n++] = (hit_t){ r, (int16_t)id };
}
static int hit_at(int x, int y) {
    for (int i = s_hit_n - 1; i >= 0; i--)
        if (ui_rect_hit(s_hits[i].r, (uint16_t)x, (uint16_t)y)) return s_hits[i].id;
    return 0;
}
int ajs_hit_tap(int x0, int y0, int x1, int y1) {
    const int id = hit_at(x0, y0);
    return id && hit_at(x1, y1) == id ? id : 0;
}

/* ---- 小部件 / Widgets ---- */

int ajs_shade(void) { return aj_style() == 0 ? 6 : 0; }

void ajs_button(uint8_t* fb, EpdRect r, const char* label, bool primary, int id) {
    aj_button(fb, r, label, primary);
    if (id) ajs_hit(r, id);
}

void ajs_center_note(uint8_t* fb, int cy, aj_icon_t icon, const char* title, const char* sub) {
    aj_icon(fb, (AJ_W - 64) / 2, cy, icon, 64, AJ_INK, AJ_WHITE);
    aj_text_center_t(fb, AJ_W / 2, cy + 96, AJ_PX_H2, title, true, AJ_T_INK, 15);
    if (sub) aj_text_center_t(fb, AJ_W / 2, cy + 156, AJ_PX_SMALL, sub, false, AJ_T_INK, 15);
}

void ajs_meter(uint8_t* fb, EpdRect r, int num, int den, bool dark) {
    const uint8_t fg = dark ? AJ_WHITE : AJ_INK, bg = dark ? AJ_INK : AJ_WHITE;
    aj_fill(fb, r, fg);
    aj_fill(fb, (EpdRect){ r.x + 3, r.y + 3, r.width - 6, r.height - 6 }, bg);
    const int w = den > 0 ? (int)((int64_t)(r.width - 10) * (num < den ? num : den) / den) : 0;
    if (w > 0) aj_fill(fb, (EpdRect){ r.x + 5, r.y + 5, w, r.height - 10 }, fg);
}

void ajs_tag(uint8_t* fb, int x, int y, const char* t, bool dark) {
    const int w = aj_text_w(AJ_PX_TINY, t, true) + 24;
    if (dark) {
        aj_fill(fb, (EpdRect){ x, y, w, 40 }, AJ_WHITE);
        aj_text_t(fb, x + 12, y + 5, AJ_PX_TINY, t, true, 0, 15);
    } else {
        aj_fill(fb, (EpdRect){ x, y, w, 40 }, AJ_INK);
        aj_text_t(fb, x + 12, y + 5, AJ_PX_TINY, t, true, 15, 0);
    }
}

void ajs_dash_h(uint8_t* fb, int x, int y, int w, int dash) {
    for (int i = 0; i < w; i += 2 * dash) aj_fill(fb, (EpdRect){ x + i, y, i + dash <= w ? dash : w - i, 1 }, AJ_INK);
}

void ajs_dash_v(uint8_t* fb, int x, int y, int h, int dash) {
    for (int i = 0; i < h; i += 2 * dash) aj_fill(fb, (EpdRect){ x, y + i, 1, i + dash <= h ? dash : h - i }, AJ_INK);
}

void ajs_stepper(uint8_t* fb, int y, const char* label, int value, int id_minus) {
    const int sh = ajs_shade();
    EpdRect c = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 124 };
    aj_card(fb, c);
    aj_text_t(fb, c.x + 26, c.y + (c.height - sh - AJ_PX_BODY) / 2 - 4, AJ_PX_BODY, label, true, AJ_T_INK, 15);
    const int bw = 84, xr = c.x + c.width - sh - 20, by = c.y + (c.height - sh - 84) / 2;
    ajs_button(fb, (EpdRect){ xr - bw, by, bw, 84 }, "+", false, id_minus + 1);
    char v[12];
    snprintf(v, sizeof(v), "%d", value);
    aj_text_center_t(fb, xr - bw - 66, c.y + (c.height - sh - 48) / 2 - 4, 48, v, true, AJ_T_INK, 15);
    ajs_button(fb, (EpdRect){ xr - 2 * bw - 132, by, bw, 84 }, "-", false, id_minus);
}

/* ---- 生僻字字体 / Rare-glyph font ---- */

void ajs_font_begin(ajs_font_t* f) {
    f->on = ttf_slot_is_builtin(TTF_SLOT_SYS) && ttf_slot_ready(TTF_SLOT_READ) && !ttf_slot_is_builtin(TTF_SLOT_READ);
    if (f->on) ttf_scope_begin(&f->sc, TTF_SLOT_READ);
}

void ajs_font_end(ajs_font_t* f) {
    if (f->on) ttf_scope_end(&f->sc);
    f->on = false;
}

/* ---- 下载 / Downloads ---- */

// 学习数据托管在背单词同一个仓库的 study/ 目录（跟默认分支走，主会话推送）。
// Study data lives in the study/ folder of the words repository (default branch).
#ifndef AJS_DL_REPO
#define AJS_DL_REPO "xyc0677/ajie-words"
#endif
#ifndef AJS_DL_REF
#define AJS_DL_REF "main"
#endif
#define DL_FILES 8
#define DL_URLS 3

typedef struct {
    char rel[DL_FILES][48];
    int n;
    int kb;
} dl_job_t;

static dl_job_t* s_job;              ///< PSRAM
static volatile ajs_dl_state_t s_state;
static volatile bool s_cancel, s_quit, s_start, s_finished;
static volatile esp_err_t s_result;
static volatile uint64_t s_done, s_base;
static volatile int s_file, s_mirror;
static uint64_t s_free;
static bool s_net;
static TaskHandle_t s_task;
static int s_drawn_pct;
static int64_t s_drawn_ms;

static bool on_progress(uint64_t done, uint64_t total, void* user) {
    (void)total;
    (void)user;
    s_done = s_base + done;
    return !s_cancel;
}

static void worker(void* arg) {
    (void)arg;
    char* url = ajs_alloc(256);
    char* path = ajs_alloc(160);
    while (!s_quit && url && path) {
        if (!s_start) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        s_start = false;
        esp_err_t err = ESP_OK;
        s_base = 0;
        for (int i = 0; i < s_job->n && err == ESP_OK && !s_cancel; i++) {
            s_file = i;
            snprintf(path, 160, AJS_DIR "/%s", s_job->rel[i]);
            char* slash = strrchr(path, '/');
            if (slash) { *slash = 0; ajs_mkdirs(path); *slash = '/'; }
            err = ESP_FAIL;
            for (int m = 0; m < DL_URLS && !s_cancel; m++) {
                s_mirror = m;
                // 国内访问 GitHub 慢，jsDelivr 放前面。/ GitHub is slow from mainland China; jsDelivr first.
                if (m == 0) snprintf(url, 256, "https://cdn.jsdelivr.net/gh/%s@%s/study/%s", AJS_DL_REPO, AJS_DL_REF, s_job->rel[i]);
                else if (m == 1) snprintf(url, 256, "https://fastly.jsdelivr.net/gh/%s@%s/study/%s", AJS_DL_REPO, AJS_DL_REF, s_job->rel[i]);
                else snprintf(url, 256, "https://raw.githubusercontent.com/%s/%s/study/%s", AJS_DL_REPO, AJS_DL_REF, s_job->rel[i]);
                err = ajie_https_download(url, path, s_free, on_progress, NULL);
                if (err == ESP_OK || err == ESP_ERR_INVALID_STATE || err == ESP_ERR_NO_MEM) break;
                ESP_LOGW(TAG, "%s mirror %d failed: %s", s_job->rel[i], m, esp_err_to_name(err));
            }
            struct stat st;
            if (err == ESP_OK && stat(path, &st) == 0) s_base += (uint64_t)st.st_size;
        }
        if (s_cancel && err != ESP_OK) err = ESP_ERR_INVALID_STATE;
        s_result = err;
        s_finished = true;
    }
    free(url);
    free(path);
    s_task = NULL;
    vTaskDelete(NULL);
}

bool ajs_dl_begin(const char* const* rel, int n, int kb, char* msg, size_t msg_n) {
    msg[0] = 0;
    if (ajs_dl_active()) return false;
    read_pico_sd_info_t sd = { 0 };
    read_pico_sd_get_info(&sd);
    if (!sd.mounted) { snprintf(msg, msg_n, "没有 TF 卡，学习数据要存在卡上"); return false; }
    if (sd.free_bytes < (uint64_t)kb * 1024u + 2u * 1024u * 1024u) { snprintf(msg, msg_n, "TF 卡空间不足"); return false; }
    if (!s_job) s_job = ajs_alloc(sizeof(dl_job_t));
    if (!s_job) { snprintf(msg, msg_n, "内存不足，无法下载"); return false; }
    memset(s_job, 0, sizeof(*s_job));
    for (int i = 0; i < n && i < DL_FILES; i++) snprintf(s_job->rel[i], sizeof(s_job->rel[i]), "%s", rel[i]);
    s_job->n = n < DL_FILES ? n : DL_FILES;
    s_job->kb = kb > 0 ? kb : 1;
    s_free = sd.free_bytes;
    s_cancel = s_finished = s_start = s_quit = false;
    s_done = s_base = 0;
    s_file = s_mirror = 0;
    s_drawn_pct = 0;
    if (!s_net) {
        aj_net_state_t st = ajie_session_begin();
        if (st == AJ_NET_NO_WIFI) { s_state = AJS_DL_NO_WIFI; return true; }
        if (st == AJ_NET_FAILED) { snprintf(msg, msg_n, "无法启动 Wi-Fi，稍后再试"); ajie_session_end(); return false; }
        s_net = true;
    }
    s_state = AJS_DL_CONNECTING;
    return true;
}

static ajs_dl_state_t finish(ajs_dl_state_t st) {
    s_state = AJS_DL_IDLE;
    s_cancel = false;
    return st;
}

ajs_dl_state_t ajs_dl_poll(int64_t now_ms) {
    if (s_state == AJS_DL_NO_WIFI) return finish(AJS_DL_NO_WIFI);
    if (s_state == AJS_DL_CONNECTING) {
        const aj_net_state_t n = ajie_session_poll();
        if (n == AJ_NET_FAILED || s_cancel) {
            ajie_session_end();
            s_net = false;
            return finish(s_cancel ? AJS_DL_CANCELLED : AJS_DL_FAILED);
        }
        if (n != AJ_NET_READY) return AJS_DL_CONNECTING;
        // 工作任务等 Wi-Fi 起来再建（Wi-Fi 初始化要内部内存）。/ Create the worker after Wi-Fi is up.
        if (!s_task && xTaskCreatePinnedToCore(worker, "studydl", 10240, NULL, 4, &s_task, 1) != pdPASS) {
            s_task = NULL;
            return finish(AJS_DL_FAILED);
        }
        s_start = true;
        s_state = AJS_DL_RUNNING;
        s_drawn_ms = now_ms;
        return AJS_DL_RUNNING;
    }
    if (s_state == AJS_DL_RUNNING && s_finished) {
        s_finished = false;
        const esp_err_t err = s_result;
        if (err == ESP_OK) return finish(AJS_DL_OK);
        if (err == ESP_ERR_INVALID_STATE) return finish(AJS_DL_CANCELLED);
        if (err == ESP_ERR_NO_MEM) return finish(AJS_DL_NO_SPACE);
        return finish(AJS_DL_FAILED);
    }
    return s_state;
}

static int pct_now(void) {
    const uint64_t total = (uint64_t)s_job->kb * 1024u;
    int pct = total ? (int)(s_done * 100 / total) : 0;
    return pct > 100 ? 100 : pct;
}

bool ajs_dl_should_redraw(int64_t now_ms) {
    if (s_state != AJS_DL_RUNNING || !s_job) return false;
    // 墨水屏刷新慢：进度每变 5% 且隔 1.5 秒才重画。/ Redraw on 5% steps at most every 1.5 s.
    if (pct_now() - s_drawn_pct < 5 || now_ms - s_drawn_ms < 1500) return false;
    s_drawn_ms = now_ms;
    return true;
}

void ajs_dl_cancel(void) { if (ajs_dl_active()) s_cancel = true; }
bool ajs_dl_cancelling(void) { return s_cancel; }
bool ajs_dl_active(void) { return s_state == AJS_DL_CONNECTING || s_state == AJS_DL_RUNNING; }

void ajs_dl_stop(void) {
    s_quit = true;
    s_cancel = true;
    s_start = false;
    // 等工作任务收尾（最多 20 秒）再断网。/ Wait for the worker (up to 20 s) before disconnecting.
    for (int i = 0; i < 200 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (s_net) ajie_session_end();
    s_net = false;
    s_state = AJS_DL_IDLE;
    s_cancel = false;
    free(s_job);
    s_job = NULL;
}

void ajs_dl_render(uint8_t* fb, const char* title, int cancel_id) {
    if (s_state == AJS_DL_CONNECTING || !s_job) {
        ajs_center_note(fb, AJ_H / 2 - 220, AJ_ICON_WIFI, "正在连接 Wi-Fi", title);
    } else {
        char sub[80];
        snprintf(sub, sizeof(sub), "第 %d / %d 个文件 · 线路 %d", s_file + 1, s_job->n, s_mirror + 1);
        ajs_center_note(fb, AJ_H / 2 - 220, AJ_ICON_LIBRARY, title, sub);
        const int pct = pct_now();
        const int y = AJ_H / 2 + 30;
        ajs_meter(fb, (EpdRect){ AJ_MARGIN + 40, y, AJ_W - 2 * AJ_MARGIN - 80, 24 }, pct, 100, false);
        char t[64];
        snprintf(t, sizeof(t), "%u KB（%d%%）", (unsigned)(s_done / 1024), pct);
        aj_text_center_t(fb, AJ_W / 2, y + 44, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
        s_drawn_pct = pct;
    }
    ajs_button(fb, (EpdRect){ AJ_MARGIN, AJ_H - 190, AJ_W - 2 * AJ_MARGIN, 92 }, s_cancel ? "正在取消…" : "取消", false, cancel_id);
}

const char* ajs_dl_message(ajs_dl_state_t st) {
    switch (st) {
        case AJS_DL_OK: return "下载完成";
        case AJS_DL_CANCELLED: return "已取消下载";
        case AJS_DL_NO_SPACE: return "TF 卡空间不足或写入失败";
        case AJS_DL_FAILED: return "下载失败，换了几条线路都不行";
        case AJS_DL_NO_WIFI: return "还没有连过 Wi-Fi，先在「传书」里连接";
        default: return "";
    }
}

/* ---- 页面之间 / Between pages ---- */

static char* s_req_text;  ///< PSRAM
static char s_req_title[48];

void ajs_hanzi_request(const char* title, const char* text) {
    free(s_req_text);
    s_req_text = NULL;
    const size_t n = strlen(text);
    s_req_text = ajs_alloc(n + 1);
    if (s_req_text) memcpy(s_req_text, text, n + 1);
    snprintf(s_req_title, sizeof(s_req_title), "%s", title ? title : "");
}

bool ajs_hanzi_take(char* title, size_t tn, char** text) {
    if (!s_req_text) return false;
    snprintf(title, tn, "%s", s_req_title);
    *text = s_req_text;  // 调用方 free / The caller frees
    s_req_text = NULL;
    return true;
}
