/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 最小 i18n，说明见 ajie_i18n.h。映射表按字节序建一张下标索引，二分查找；索引在第一次切到英文时建（约 1 KB）。
 * AJie minimal i18n, see ajie_i18n.h. The table gets a byte-order index built once, binary-searched; the index is
 * built the first time English is needed (about 1 KB).
 */
#include "ajie_i18n.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs.h"

static const char* TAG = "ajie_i18n";
#define NS "ajie_ui"

volatile uint8_t g_aj_lang = AJ_LANG_ZH;
volatile uint8_t g_aj_ui_large = 0;

typedef struct {
    const char* zh;
    const char* en;
} tr_t;

#define AJ_TR(zh, en) { zh, en },
static const tr_t k_tab[] = {
#include "ajie_i18n_tab.inc"
};
#undef AJ_TR
#define TAB_N ((int)(sizeof(k_tab) / sizeof(k_tab[0])))

static uint16_t* s_idx;  // 按 zh 字节序排好的下标 / indices sorted by the bytes of zh
static bool s_idx_failed;

static int cmp_idx(const void* a, const void* b) {
    return strcmp(k_tab[*(const uint16_t*)a].zh, k_tab[*(const uint16_t*)b].zh);
}

static bool build_index(void) {
    if (s_idx) return true;
    if (s_idx_failed) return false;
    uint16_t* idx = heap_caps_malloc(sizeof(uint16_t) * TAB_N, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!idx) idx = malloc(sizeof(uint16_t) * TAB_N);
    if (!idx) { s_idx_failed = true; return false; }
    for (int i = 0; i < TAB_N; i++) idx[i] = (uint16_t)i;
    qsort(idx, (size_t)TAB_N, sizeof(uint16_t), cmp_idx);
    s_idx = idx;
    ESP_LOGI(TAG, "English table: %d entries", TAB_N);
    return true;
}

const char* aj_tr_en(const char* zh) {
    if (!build_index()) return zh;
    int lo = 0, hi = TAB_N - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const int c = strcmp(zh, k_tab[s_idx[mid]].zh);
        if (c == 0) return k_tab[s_idx[mid]].en;
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return zh;
}

void ajie_i18n_init(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t v;
    if (nvs_get_u8(h, "lang", &v) == ESP_OK && v < AJ_LANG_COUNT) g_aj_lang = v;
    if (nvs_get_u8(h, "large", &v) == ESP_OK) g_aj_ui_large = v ? 1 : 0;
    nvs_close(h);
}

static void put(const char* key, uint8_t v) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, key, v);
    nvs_commit(h);
    nvs_close(h);
}

aj_lang_t ajie_i18n_lang(void) { return (aj_lang_t)g_aj_lang; }

void ajie_i18n_set_lang(aj_lang_t lang) {
    if (lang >= AJ_LANG_COUNT) return;
    g_aj_lang = (uint8_t)lang;
    put("lang", (uint8_t)lang);
}

bool ajie_i18n_ui_large(void) { return g_aj_ui_large != 0; }

void ajie_i18n_set_ui_large(bool large) {
    g_aj_ui_large = large ? 1 : 0;
    put("large", g_aj_ui_large);
}

const char* ajie_i18n_lang_name(aj_lang_t lang) { return lang == AJ_LANG_EN ? "English" : "中文"; }
