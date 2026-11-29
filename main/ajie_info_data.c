/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 行情与状态卡片数据。见 ajie_info_data.h。/ AJie market and status-card data. See ajie_info_data.h.
 */
#include "ajie_info_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_agenda.h"
#include "esp_heap_caps.h"

#define MK_FILE AJ_INFO_DIR "/market.bin"
#define CD_FILE AJ_INFO_DIR "/cards.bin"
#define MK_MAGIC 0x4B4D4A41u  // "AJMK"
#define CD_MAGIC 0x44434A41u  // "AJCD"

typedef struct { uint32_t magic, size, n, updated; } head_t;

// 两份缓冲：当前与待换上。都在 PSRAM。/ Two buffers, current and pending, both in PSRAM.
typedef struct {
    aj_quote_t q[AJ_QUOTE_MAX];
    int n;
    uint32_t updated;
} mk_t;

static mk_t* s_mk;
static mk_t* s_mk_pend;
static volatile bool s_mk_has_pend;
static bool s_mk_loaded;
static aj_cards_t* s_cd;
static aj_cards_t* s_cd_pend;
static volatile bool s_cd_has_pend;
static bool s_cd_loaded;

static bool save(const char* path, uint32_t magic, uint32_t n, uint32_t updated, const void* data, size_t size) {
    ajie_info_mkdir();
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE* f = fopen(tmp, "wb");
    if (!f) return false;
    const head_t h = { magic, (uint32_t)size, n, updated };
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1 && fwrite(data, size, 1, f) == 1;
    ok = fclose(f) == 0 && ok;
    if (ok) { remove(path); ok = rename(tmp, path) == 0; }
    else remove(tmp);
    return ok;
}

static bool load(const char* path, uint32_t magic, void* data, size_t size, uint32_t* n, uint32_t* updated) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    head_t h;
    const bool ok = fread(&h, sizeof(h), 1, f) == 1 && h.magic == magic && h.size == size && fread(data, size, 1, f) == 1;
    fclose(f);
    if (ok) { *n = h.n; *updated = h.updated; }
    return ok;
}

static void mk_init(void) {
    if (s_mk_loaded) return;
    s_mk_loaded = true;
    s_mk = heap_caps_calloc(1, sizeof(mk_t), MALLOC_CAP_SPIRAM);
    s_mk_pend = heap_caps_calloc(1, sizeof(mk_t), MALLOC_CAP_SPIRAM);
    if (!s_mk) return;
    uint32_t n = 0, up = 0;
    if (load(MK_FILE, MK_MAGIC, s_mk->q, sizeof(s_mk->q), &n, &up) && n <= AJ_QUOTE_MAX) {
        s_mk->n = (int)n;
        s_mk->updated = up;
        for (int i = 0; i < s_mk->n; i++) {
            s_mk->q[i].sym[sizeof(s_mk->q[i].sym) - 1] = 0;
            s_mk->q[i].name[sizeof(s_mk->q[i].name) - 1] = 0;
            s_mk->q[i].cur[sizeof(s_mk->q[i].cur) - 1] = 0;
            if (s_mk->q[i].npts > AJ_QUOTE_PTS) s_mk->q[i].npts = 0;
        }
    } else memset(s_mk, 0, sizeof(*s_mk));
}

const aj_quote_t* ajie_market_quotes(int* n) {
    mk_init();
    if (s_mk_has_pend && s_mk && s_mk_pend) {
        mk_t* t = s_mk;
        s_mk = s_mk_pend;
        s_mk_pend = t;
        s_mk_has_pend = false;
    }
    *n = s_mk ? s_mk->n : 0;
    return s_mk ? s_mk->q : NULL;
}

uint32_t ajie_market_updated(void) {
    int n;
    ajie_market_quotes(&n);
    return s_mk ? s_mk->updated : 0;
}

void ajie_market_replace(const aj_quote_t* q, int n, uint32_t updated) {
    mk_init();
    if (!s_mk_pend || n > AJ_QUOTE_MAX) return;
    // 主线程还没换上上一份时直接覆盖待换缓冲。/ Overwrite the pending buffer if the last one was not taken yet.
    s_mk_has_pend = false;
    memset(s_mk_pend, 0, sizeof(*s_mk_pend));
    memcpy(s_mk_pend->q, q, sizeof(*q) * (size_t)n);
    s_mk_pend->n = n;
    s_mk_pend->updated = updated;
    save(MK_FILE, MK_MAGIC, (uint32_t)n, updated, s_mk_pend->q, sizeof(s_mk_pend->q));
    s_mk_has_pend = true;
}

static void cd_init(void) {
    if (s_cd_loaded) return;
    s_cd_loaded = true;
    s_cd = heap_caps_calloc(1, sizeof(aj_cards_t), MALLOC_CAP_SPIRAM);
    s_cd_pend = heap_caps_calloc(1, sizeof(aj_cards_t), MALLOC_CAP_SPIRAM);
    if (!s_cd) return;
    uint32_t n = 0, up = 0;
    if (!load(CD_FILE, CD_MAGIC, s_cd, sizeof(*s_cd), &n, &up)) memset(s_cd, 0, sizeof(*s_cd));
    s_cd->gh_user[sizeof(s_cd->gh_user) - 1] = 0;
    for (int i = 0; i < AJ_CARD_JSON; i++) {
        s_cd->cj[i].name[sizeof(s_cd->cj[i].name) - 1] = 0;
        s_cd->cj[i].value[sizeof(s_cd->cj[i].value) - 1] = 0;
        s_cd->cj[i].unit[sizeof(s_cd->cj[i].unit) - 1] = 0;
    }
}

const aj_cards_t* ajie_cards_get(void) {
    cd_init();
    if (s_cd_has_pend && s_cd && s_cd_pend) {
        aj_cards_t* t = s_cd;
        s_cd = s_cd_pend;
        s_cd_pend = t;
        s_cd_has_pend = false;
    }
    static const aj_cards_t k_empty;
    return s_cd ? s_cd : &k_empty;
}

void ajie_cards_replace(const aj_cards_t* c) {
    cd_init();
    if (!s_cd_pend) return;
    s_cd_has_pend = false;
    *s_cd_pend = *c;
    save(CD_FILE, CD_MAGIC, 1, c->updated, s_cd_pend, sizeof(*s_cd_pend));
    s_cd_has_pend = true;
}
