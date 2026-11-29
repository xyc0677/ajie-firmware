/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 生活工具共用实现：数据文件、NVS 小块、照片贴图、方块数字键盘、网页扩展分发。
 * Shared implementation for AJie's life tools: data files, NVS blobs, photo blits, Blocks number pad,
 * web extension dispatch.
 */
#include "ajie_life.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ajie_habits.h"
#include "ajie_ledger.h"
#include "ajie_lunar.h"
#include "ajie_ui.h"
#include "book_image.h"
#include "esp_heap_caps.h"
#include "ajie_userdata.h"  // AJie：按用户分数据 / AJie: per-user data
#include "nvs.h"
#include "read_pico_sd.h"

#define PHOTO_MAX (2u * 1024u * 1024u)

/* ---- 存储 / Storage ---- */

// 当前用户的数据文件路径（默认用户仍是 AJ_LIFE_DIR）。/ The current user's data file path (default user: AJ_LIFE_DIR).
static void life_path(char* out, size_t n, const char* name) {
#ifdef ESP_PLATFORM
    ajie_user_path(out, n, name);
#else
    snprintf(out, n, AJ_LIFE_DIR "/%s", name);
#endif
}

bool aj_life_card(void) {
    read_pico_sd_info_t info = {0};
    return read_pico_sd_get_info(&info) == ESP_OK && info.mounted;
}

char* aj_life_read(const char* name, size_t* len) {
    if (len) *len = 0;
    if (!aj_life_card()) return NULL;
    char path[256];
    life_path(path, sizeof(path), name);
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = n >= 0 && n < 4 * 1024 * 1024 ? heap_caps_malloc((size_t)n + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
    if (buf && n > 0 && fread(buf, (size_t)n, 1, f) != 1) { free(buf); buf = NULL; }
    fclose(f);
    if (!buf) return NULL;
    buf[n] = 0;
    if (len) *len = (size_t)n;
    return buf;
}

bool aj_life_write(const char* name, const char* data, size_t len) {
    if (!aj_life_card()) return false;
    mkdir(AJ_LIFE_DIR, 0775);
    char path[256], tmp[264];
    life_path(path, sizeof(path), name);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE* f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = (len == 0 || fwrite(data, len, 1, f) == 1);
    if (fclose(f) != 0) ok = false;
    if (ok) {
        unlink(path);  // FAT 上 rename 不覆盖 / rename does not overwrite on FAT
        ok = rename(tmp, path) == 0;
    }
    if (!ok) unlink(tmp);
    return ok;
}

bool aj_life_nvs_get(const char* key, void* buf, size_t* len) {
    nvs_handle_t h;
    if (ajie_user_nvs_open("ajlife", NVS_READONLY, &h) != ESP_OK) return false;
    bool ok = nvs_get_blob(h, key, buf, len) == ESP_OK;
    nvs_close(h);
    return ok;
}

bool aj_life_nvs_set(const char* key, const void* buf, size_t len) {
    nvs_handle_t h;
    if (ajie_user_nvs_open("ajlife", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_blob(h, key, buf, len) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

bool aj_life_today(int* day) {
    int y, mo, d, wd, h, mi;
    if (!aj_local_time(&y, &mo, &d, &wd, &h, &mi)) return false;
    *day = ajie_days_from_civil(y, mo, d);
    return true;
}

/* ---- 照片 / Photos ---- */

bool aj_is_image_name(const char* n) {
    const char* e = strrchr(n, '.');
    return n[0] != '.' && e && (!strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg") || !strcasecmp(e, ".png"));
}

bool aj_photo_decode(const uint8_t* data, size_t len, uint8_t** px, uint16_t* w, uint16_t* h) {
    *px = NULL;
    return len && len <= PHOTO_MAX && book_image_decode(data, len, 648u * 1000u, px, w, h) && *px;
}

bool aj_photo_load(const char* path, uint8_t** px, uint16_t* w, uint16_t* h) {
    *px = NULL;
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= 0 || (size_t)st.st_size > PHOTO_MAX) return false;
    uint8_t* data = heap_caps_malloc((size_t)st.st_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    FILE* f = data ? fopen(path, "rb") : NULL;
    bool ok = f && fread(data, (size_t)st.st_size, 1, f) == 1;
    if (f) fclose(f);
    if (ok) ok = aj_photo_decode(data, (size_t)st.st_size, px, w, h);
    free(data);
    return ok;
}

// 最近邻缩放逐行贴（684 字节行缓冲，静态）。/ Nearest-neighbour scaling row by row (684-byte static row buffer).
void aj_photo_blit(uint8_t* fb, EpdRect r, const uint8_t* px, int sw, int sh, bool fill) {
    if (!px || sw <= 0 || sh <= 0 || r.width <= 0 || r.width > AJ_W) return;
    static uint8_t row[AJ_W];
    int cx = 0, cy = 0, cw = sw, ch = sh;        // 源区域 / source window
    EpdRect d = r;                               // 目标区域 / destination
    if (fill) {
        if ((int64_t)sw * r.height > (int64_t)sh * r.width) { cw = (int)((int64_t)sh * r.width / r.height); cx = (sw - cw) / 2; }
        else { ch = (int)((int64_t)sw * r.height / r.width); cy = (sh - ch) / 2; }
    } else {
        aj_fill(fb, r, AJ_WHITE);
        if ((int64_t)sw * r.height > (int64_t)sh * r.width) { d.height = (int)((int64_t)sh * r.width / sw); d.y += (r.height - d.height) / 2; }
        else { d.width = (int)((int64_t)sw * r.height / sh); d.x += (r.width - d.width) / 2; }
    }
    if (d.width <= 0 || d.height <= 0) return;
    for (int y = 0; y < d.height; y++) {
        const int sy = cy + (int)((int64_t)y * ch / d.height);
        for (int x = 0; x < d.width; x++) row[x] = px[sy * sw + cx + (int)((int64_t)x * cw / d.width)];
        aj_blit_gray(fb, d.x, d.y + y, d.width, 1, row, d.width);
    }
}

/* ---- 打卡格与方块条 / Check cells and block bars ---- */

void aj_mark_cell(uint8_t* fb, EpdRect c, int v, int goal) {
    if (goal < 1) goal = 1;
    aj_fill(fb, c, AJ_WHITE);
    if (v >= goal) { aj_fill(fb, c, AJ_INK); return; }
    aj_round_stroke(fb, c, 0, 3, AJ_INK);
    if (v <= 0) return;
    if (v * 2 < goal) {
        const int s = c.width / 3;
        aj_fill(fb, (EpdRect){ c.x + (c.width - s) / 2, c.y + (c.height - s) / 2, s, s }, AJ_INK);
    } else aj_hatch(fb, (EpdRect){ c.x + 3, c.y + 3, c.width - 6, c.height - 6 }, 8, 3);
}

void aj_block_bar(uint8_t* fb, EpdRect r, bool hatched) {
    if (r.width < 4) { aj_fill(fb, r, AJ_INK); return; }
    if (!hatched) { aj_fill(fb, r, AJ_INK); return; }
    aj_round_stroke(fb, r, 0, 3, AJ_INK);
    aj_hatch(fb, (EpdRect){ r.x + 3, r.y + 3, r.width - 6, r.height - 6 }, 9, 3);
}

/* ---- 数字键盘 / Number pad ---- */

void aj_keypad(uint8_t* fb, EpdRect a, int cols, int rows, const char* const* labels, uint32_t dark, EpdRect* rects) {
    const int gap = 12, kw = (a.width - (cols - 1) * gap) / cols, kh = (a.height - (rows - 1) * gap) / rows;
    for (int i = 0; i < cols * rows; i++) {
        EpdRect k = { a.x + (i % cols) * (kw + gap), a.y + (i / cols) * (kh + gap), kw, kh };
        rects[i] = labels[i][0] ? k : (EpdRect){ 0 };
        if (!labels[i][0]) continue;
        const bool dk = (dark >> i) & 1u;
        aj_button(fb, k, "", dk);
        const int sh = aj_style() == 0 ? 6 : 0;
        const int px = strlen(labels[i]) <= 2 ? 52 : AJ_PX_BODY;
        aj_text_center_t(fb, k.x + (kw - sh) / 2, k.y + (kh - sh) / 2 - px / 2 - 4, px, labels[i], true, dk ? 15 : AJ_T_INK, dk ? 0 : 15);
    }
}

int aj_keypad_hit(const EpdRect* rects, const char* const* labels, int n, int x, int y) {
    for (int i = 0; i < n; i++)
        if (labels[i][0] && rects[i].width && x >= rects[i].x && x < rects[i].x + rects[i].width && y >= rects[i].y &&
            y < rects[i].y + rects[i].height)
            return i;
    return -1;
}

void aj_num_edit(char* buf, size_t cap, const char* key, int max_int, int max_dec) {
    size_t n = strlen(buf);
    if (!strcmp(key, "清零")) { buf[0] = 0; return; }
    if (!strcmp(key, "退格")) { if (n) buf[n - 1] = 0; return; }
    const char* dot = strchr(buf, '.');
    if (!strcmp(key, ".")) {
        if (dot || max_dec <= 0 || n + 2 >= cap) return;
        if (!n) strcpy(buf, "0.");
        else strcat(buf, ".");
        return;
    }
    if (key[0] < '0' || key[0] > '9' || key[1] || n + 1 >= cap) return;
    if (dot) { if ((int)strlen(dot + 1) >= max_dec) return; }
    else {
        if (n == 1 && buf[0] == '0') n = 0;  // 去掉前导零 / Drop a leading zero
        if ((int)n >= max_int) return;
    }
    buf[n] = key[0];
    buf[n + 1] = 0;
}

/* ---- 网页扩展 / Web extension ---- */

char* ajie_life_ext_get(const char* name) {
    if (!strcmp(name, "habits")) return ajie_habits_to_json();
    if (!strcmp(name, "ledger")) return ajie_ledger_to_json();
    return NULL;
}

esp_err_t ajie_life_ext_set(const char* name, const char* json, size_t len) {
    (void)len;
    if (!strcmp(name, "habits")) return ajie_habits_from_json(json);
    if (!strcmp(name, "ledger")) return ajie_ledger_apply_json(json);
    return ESP_ERR_NOT_FOUND;
}
