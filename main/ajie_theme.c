/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 主题：自定义诗句、屏保图片包、首页小时钟、导入导出。见 ajie_theme.h。
 * AJie theme: custom poems, screensaver packs, the small home clock, import/export. See ajie_theme.h.
 */
#include "ajie_theme.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ajie_prefs.h"
#include "ajie_ui.h"
#include "ajie_userdata.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "read_pico_sd.h"

/* ---- 自定义诗句 / Custom poems ---- */

static char* s_text;        ///< PSRAM，整份文件 / PSRAM, the whole file
static size_t s_len;
static int s_count = -1;    ///< -1 还没读 / not read yet
static int64_t s_next_try_ms;
static char s_boot[256];    ///< 上次留下的开机句（卡还没挂好时用）/ Boot line left last time (used before the card mounts)
static volatile bool s_dirty;  ///< 网页传了新文件（HTTP 任务置位，主循环重读）/ New upload (set by HTTP, reread on the main loop)

static bool card_ready(void) {
    read_pico_sd_info_t info = {0};
    return read_pico_sd_get_info(&info) == ESP_OK && info.mounted;
}

static void boot_cache_load(void) {
    nvs_handle_t h;
    s_boot[0] = 0;
    if (ajie_user_nvs_open("ajie", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof(s_boot) - 1;
    if (nvs_get_blob(h, "tbootp", s_boot, &n) != ESP_OK) n = 0;
    s_boot[n] = 0;
    nvs_close(h);
}

static void boot_cache_save(const char* line, size_t n) {
    if (n >= sizeof(s_boot)) n = sizeof(s_boot) - 1;
    nvs_handle_t h;
    if (ajie_user_nvs_open("ajie", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "tbootp", line, n);
    nvs_commit(h);
    nvs_close(h);
}

static void poems_load(void) {
    if (s_count >= 0) return;
    const int64_t now = esp_timer_get_time() / 1000;
    if (now < s_next_try_ms) return;
    s_next_try_ms = now + 5000;
    if (!card_ready()) return;
    char path[96];
    ajie_user_path(path, sizeof(path), AJ_THEME_POEMS_FILE);
    struct stat st;
    s_count = 0;
    if (stat(path, &st) != 0 || st.st_size <= 0 || st.st_size > AJ_THEME_POEMS_MAX) return;
    s_text = heap_caps_malloc((size_t)st.st_size + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    FILE* f = s_text ? fopen(path, "rb") : NULL;
    s_len = f ? fread(s_text, 1, (size_t)st.st_size, f) : 0;
    if (f) fclose(f);
    if (!s_text) return;
    s_text[s_len] = 0;
    for (size_t i = 0; i < s_len; i++) if (s_text[i] == '\n') s_count++;
    if (s_len && s_text[s_len - 1] != '\n') s_count++;
    // 给下次开机留一句（开机图画的时候卡往往还没挂好）。/ Leave a line for the next boot (the card is often not ready yet).
    if (s_count > 0) {
        int k = (int)(esp_random() % (uint32_t)s_count);
        const char* p = s_text;
        while (k-- > 0 && (p = strchr(p, '\n'))) p++;
        if (p) {
            const char* e = strchr(p, '\n');
            boot_cache_save(p, e ? (size_t)(e - p) : strlen(p));
        }
    }
}

static void drop(void) {
    free(s_text);
    s_text = NULL;
    s_len = 0;
    s_count = -1;
    s_next_try_ms = 0;
}

static int poem_count(void) {
    if (s_dirty) { s_dirty = false; drop(); }
    poems_load();
    if (s_count > 0) return s_count;
    return s_boot[0] ? 1 : 0;
}

static bool poem_line(int index, char* out, size_t n) {
    if (s_count <= 0) {
        snprintf(out, n, "%s", s_boot);
        return out[0] != 0;
    }
    const char* p = s_text;
    for (int i = 0; i < index && p; i++) { p = strchr(p, '\n'); if (p) p++; }
    if (!p) return false;
    size_t k = 0;
    while (p[k] && p[k] != '\n' && p[k] != '\r' && k + 1 < n) { out[k] = p[k]; k++; }
    out[k] = 0;
    return k > 0;
}

static const aj_poem_src_t k_src = { poem_count, poem_line };

void ajie_theme_init(void) {
    drop();
    boot_cache_load();
    ajie_prefs_set_poem_src(&k_src);
}

/* ---- 图片包 / Packs ---- */

int ajie_theme_packs(char names[][32], int max) {
    if (!card_ready()) return 0;
    DIR* d = opendir(AJ_SAVER_ROOT);
    if (!d) return 0;
    int n = 0;
    struct dirent* e;
    char p[300];
    while (n < max && (e = readdir(d))) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= 32) continue;
        snprintf(p, sizeof(p), AJ_SAVER_ROOT "/%s", e->d_name);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) snprintf(names[n++], 32, "%.31s", e->d_name);
    }
    closedir(d);
    return n;
}

/* ---- 首页小时钟 / Small home clock ---- */

void ajie_theme_draw_small_clock(uint8_t* fb, EpdRect r) {
    int y = 0, mo = 1, d = 1, wd = 0, h = 0, mi = 0;
    const bool ok = aj_local_time(&y, &mo, &d, &wd, &h, &mi);
    char t[16], date[32], week[16];
    if (ok) {
        snprintf(t, sizeof(t), "%02d:%02d", h, mi);
        snprintf(date, sizeof(date), "%d月%d日", mo, d);
        snprintf(week, sizeof(week), "星期%s", aj_wday_names[wd]);
    } else {
        snprintf(t, sizeof(t), "--:--");
        snprintf(date, sizeof(date), "未对时");
        week[0] = 0;
    }
    const int px = 112;
    aj_text_t(fb, r.x, r.y + (r.height - px) / 2 - 10, px, t, true, AJ_T_INK, 15);
    // 右边一块黑底日期牌。/ A black date plate on the right.
    EpdRect plate = { r.x + r.width - 220, r.y + 14, 220, r.height - 28 };
    aj_card_dark(fb, plate);
    const int cx = plate.x + (plate.width - 6) / 2;
    aj_text_center_t(fb, cx, plate.y + 14, AJ_PX_H2, date, true, 15, 0);
    if (week[0]) aj_text_center_t(fb, cx, plate.y + 14 + AJ_PX_H2 + 10, AJ_PX_SMALL, week, false, 15, 0);
}

/* ---- 导入导出 / Import and export ---- */

char* ajie_theme_json(void) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "icon", ajie_prefs_icon_style());
    cJSON_AddNumberToObject(root, "deco", ajie_prefs_deco());
    cJSON_AddNumberToObject(root, "clock", ajie_prefs_clock_size());
    cJSON_AddNumberToObject(root, "poems", ajie_prefs_poems());
    cJSON_AddStringToObject(root, "pack", ajie_prefs_saver_pack());
    char names[AJ_THEME_PACKS_MAX][32];
    const int n = ajie_theme_packs(names, AJ_THEME_PACKS_MAX);
    cJSON* a = cJSON_AddArrayToObject(root, "packs");
    for (int i = 0; i < n; i++) cJSON_AddItemToArray(a, cJSON_CreateString(names[i]));
    cJSON_AddNumberToObject(root, "poem_count", s_count > 0 ? s_count : 0);
    char* out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

static bool get_int(cJSON* root, const char* k, int lo, int hi, int* v) {
    cJSON* x = cJSON_GetObjectItem(root, k);
    if (!cJSON_IsNumber(x) || x->valueint < lo || x->valueint > hi) return false;
    *v = x->valueint;
    return true;
}

esp_err_t ajie_theme_set_json(const char* json) {
    cJSON* root = cJSON_Parse(json);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); return ESP_ERR_INVALID_ARG; }
    int v;
    if (get_int(root, "icon", 0, 1, &v)) ajie_prefs_set_icon_style(v);
    if (get_int(root, "deco", 0, 2, &v)) ajie_prefs_set_deco(v);
    if (get_int(root, "clock", 0, 1, &v)) ajie_prefs_set_clock_size(v);
    if (get_int(root, "poems", 0, 1, &v)) ajie_prefs_set_poems(v);
    cJSON* pack = cJSON_GetObjectItem(root, "pack");
    if (cJSON_IsString(pack)) ajie_prefs_set_saver_pack(pack->valuestring);
    cJSON_Delete(root);
    return ESP_OK;
}

esp_err_t ajie_theme_set_poems(const char* json) {
    cJSON* root = cJSON_Parse(json);
    cJSON* text = cJSON_IsObject(root) ? cJSON_GetObjectItem(root, "text") : NULL;
    if (!cJSON_IsString(text)) { cJSON_Delete(root); return ESP_ERR_INVALID_ARG; }
    const char* in = text->valuestring;
    const size_t in_len = strlen(in);
    // 规整成内置格式“标题|作者|句…”：纯文本行记作佚名。/ Normalize to the built-in "title|author|lines" shape.
    char* out = heap_caps_malloc(in_len * 2 + 64, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out) { cJSON_Delete(root); return ESP_ERR_NO_MEM; }
    size_t o = 0;
    int lines = 0;
    for (const char* p = in; *p;) {
        const char* e = strpbrk(p, "\r\n");
        size_t n = e ? (size_t)(e - p) : strlen(p);
        while (n && (p[0] == ' ' || p[0] == '\t')) { p++; n--; }
        while (n && (p[n - 1] == ' ' || p[n - 1] == '\t')) n--;
        if (n && o + n + 40 < in_len * 2 + 64 && o + n < AJ_THEME_POEMS_MAX - 40) {
            const char* bar = memchr(p, '|', n);
            if (bar) o += (size_t)snprintf(out + o, 40, "自定义|");
            else o += (size_t)snprintf(out + o, 40, "自定义|佚名|");
            memcpy(out + o, p, n);
            o += n;
            out[o++] = '\n';
            lines++;
        }
        if (!e) break;
        p = e + 1;
    }
    cJSON_Delete(root);
    if (!lines) { free(out); return ESP_ERR_INVALID_ARG; }
    char path[96], tmp[100];
    ajie_user_path(path, sizeof(path), AJ_THEME_POEMS_FILE);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE* f = fopen(tmp, "wb");
    bool ok = f && fwrite(out, 1, o, f) == o;
    if (f) ok = fclose(f) == 0 && ok;
    free(out);
    if (!ok) { remove(tmp); return ESP_FAIL; }
    remove(path);
    if (rename(tmp, path) != 0) return ESP_FAIL;
    ajie_prefs_set_poems(1);
    s_dirty = true;
    return ESP_OK;
}
