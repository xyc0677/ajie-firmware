/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 背单词主机预览：编译背单词引擎和页面的真实代码，TF 卡换成主机目录（AJW_DIR 由 run.sh 指定），
 * 今天 = 2026-11-28 14:05，联网换成桩，按点按脚本走一遍首页、单词卡、学完、隔天复习、拼写、设置、词书、下载，
 * 再换一本日语词书（JLPT N5 样本）走卡片、假名读音测验和日语下载分区，输出 684x1216 灰度 PGM。
 * 画布与出字代码抄自 tools/ajie_preview_apps/preview.c。
 *
 * AJie words host preview: compiles the real words engine and page with the TF card replaced by a host
 * directory (AJW_DIR set by run.sh), today = 2026-11-28 14:05 and networking stubbed; a tap script walks
 * home, cards, done, next-day reviews, spelling, settings, books and downloads, then a Japanese book (JLPT N5
 * sample) through cards, the kana reading quiz and the Japanese download section, writing 684x1216 PGMs.
 * Canvas and text code are copied from tools/ajie_preview_apps/preview.c.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "ajie_net.h"
#include "ajie_prefs.h"
#include "ajie_session.h"
#include "ajie_ui.h"
#include "ajie_words.h"
#include "app.h"
#include "display.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "read_pico_pmu.h"
#include "read_pico_sd.h"
#include "ttf_font.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define W 684
#define H 1216
static uint8_t s_fb[W * H];

/* ---- 画布 / Canvas ---- */

void epd_draw_pixel(int x, int y, uint8_t color, uint8_t* fb) {
    if (x >= 0 && x < W && y >= 0 && y < H) fb[y * W + x] = color;
}
void epd_fill_rect(EpdRect r, uint8_t color, uint8_t* fb) {
    for (int y = r.y; y < r.y + r.height; y++)
        for (int x = r.x; x < r.x + r.width; x++) epd_draw_pixel(x, y, color, fb);
}
void ui_clear_page(uint8_t* fb) { memset(fb, 0xFF, W * H); }
void ui_clear_rect_fast(uint8_t* fb, EpdRect r) { epd_fill_rect(r, 0xFF, fb); }
bool ui_rect_hit(EpdRect r, uint16_t x, uint16_t y) {
    return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}
void ui_draw_full_image(uint8_t* fb, const uint8_t* img) { (void)img; ui_clear_page(fb); }
void ui_menu_handle_set_enabled(bool enabled) { (void)enabled; }
enum EpdDrawError update_display_area_with(EpdiyHighlevelState* hl, const EpdWaveform* w, enum EpdDrawMode m, EpdRect a) {
    (void)hl; (void)w; (void)m; (void)a; return EPD_DRAW_SUCCESS;
}
void guard_draw_result(EpdiyHighlevelState* hl, enum EpdDrawError r) { (void)hl; (void)r; }
const EpdWaveform E0470_WAVEFORM;

/* ---- 字体 / Font ---- */

static stbtt_fontinfo s_font;
static unsigned char* s_font_data;
static int s_weight = 400;

static void font_load(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    s_font_data = malloc((size_t)n);
    if (fread(s_font_data, 1, (size_t)n, f) != (size_t)n) exit(1);
    fclose(f);
    if (!stbtt_InitFont(&s_font, s_font_data, 0)) { fprintf(stderr, "bad font\n"); exit(1); }
}

static int utf8_decode(const char** p) {
    const unsigned char* s = (const unsigned char*)*p;
    int c = s[0], n = 1;
    if (c >= 0xF0) { c = ((s[0] & 7) << 18) | ((s[1] & 63) << 12) | ((s[2] & 63) << 6) | (s[3] & 63); n = 4; }
    else if (c >= 0xE0) { c = ((s[0] & 15) << 12) | ((s[1] & 63) << 6) | (s[2] & 63); n = 3; }
    else if (c >= 0xC0) { c = ((s[0] & 31) << 6) | (s[1] & 63); n = 2; }
    *p += n;
    return c;
}

// 字体槽的桩：预览只有内置字体。/ Font slot stubs: the preview has only the built-in font.
bool ttf_slot_is_builtin(int slot) { (void)slot; return true; }
bool ttf_slot_ready(int slot) { (void)slot; return true; }
void ttf_scope_begin(ttf_scope_t* scope, int slot) { (void)scope; (void)slot; }
void ttf_scope_end(ttf_scope_t* scope) { (void)scope; }
int ttf_get_weight(void) { return s_weight; }
void ttf_set_weight(int w) { s_weight = w; }
int ttf_ascender_px(int px) {
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&s_font, &asc, &desc, &gap);
    return (int)lroundf(asc * stbtt_ScaleForPixelHeight(&s_font, (float)px));
}
int ttf_text_width_px(int px, const char* text) {
    float sc = stbtt_ScaleForPixelHeight(&s_font, (float)px);
    float w = 0;
    for (const char* p = text; *p;) {
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&s_font, utf8_decode(&p), &adv, &lsb);
        w += adv * sc;
    }
    return (int)lroundf(w);
}
void ttf_draw_text_px(uint8_t* fb, int x, int y, int px, const char* text,
                      enum EpdFontFlags align, uint8_t fg, uint8_t bg) {
    (void)align;
    float sc = stbtt_ScaleForPixelHeight(&s_font, (float)px);
    float cx = (float)x;
    const int bold = 0;  // 真机内置字体是固定字重，预览也不加粗。/ The device font is static; no fake bold.
    for (const char* p = text; *p;) {
        int cp = utf8_decode(&p);
        if (!stbtt_FindGlyphIndex(&s_font, cp) && cp > 0x20) fprintf(stderr, "missing glyph U+%04X\n", cp);
        int adv, lsb, x0, y0, x1, y1;
        stbtt_GetCodepointHMetrics(&s_font, cp, &adv, &lsb);
        stbtt_GetCodepointBitmapBox(&s_font, cp, sc, sc, &x0, &y0, &x1, &y1);
        int gw = x1 - x0, gh = y1 - y0;
        if (gw > 0 && gh > 0) {
            unsigned char* bm = calloc((size_t)(gw * gh), 1);
            stbtt_MakeCodepointBitmap(&s_font, bm, gw, gh, gw, sc, sc, cp);
            for (int b = 0; b <= bold; b++)
                for (int j = 0; j < gh; j++)
                    for (int i = 0; i < gw; i++) {
                        int a = bm[j * gw + i];
                        if (a < 40) continue;
                        int X = (int)cx + x0 + i + b, Y = y + y0 + j;
                        if (X < 0 || X >= W || Y < 0 || Y >= H) continue;
                        int v = (bg + a * (fg - bg) / 255) << 4;
                        int old = fb[Y * W + X];
                        fb[Y * W + X] = (uint8_t)(b ? (fg < bg ? (v < old ? v : old) : (v > old ? v : old)) : v);
                    }
            free(bm);
        }
        cx += adv * sc;
    }
}

/* ---- 设备数据 / Device data ---- */

// 2026-11-28 06:05 UTC = 北京时间 14:05。/ 14:05 Beijing time.
static pmu_snapshot_t s_pmu = {
    .status_ok = true, .time_ok = true, .battery_mv = 3987, .soc_permille = 760,
    .charge_state = PMU_CHARGE_NOT_CHARGING, .unix_sec = 1795845900u, .time_synced = 1,
};
bool read_pico_pmu_ready(void) { return true; }
const pmu_snapshot_t* read_pico_pmu_get(void) { return &s_pmu; }
esp_err_t read_pico_pmu_refresh(void) { return ESP_OK; }
esp_err_t read_pico_pmu_poll(void) { return ESP_OK; }
static uint32_t s_rng = 12345;
uint32_t esp_random(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5; return s_rng; }
int64_t esp_timer_get_time(void) { return 0; }

// 联网与 TF 卡信息的桩。/ Network and TF info stubs.
esp_err_t read_pico_sd_get_info(read_pico_sd_info_t* info) {
    memset(info, 0, sizeof(*info));
    info->present = info->mounted = true;
    info->free_bytes = 1ull << 30;
    return ESP_OK;
}
aj_net_state_t ajie_session_begin(void) { return AJ_NET_CONNECTING; }
aj_net_state_t ajie_session_poll(void) { return AJ_NET_READY; }
void ajie_session_end(void) {}
esp_err_t ajie_https_download(const char* url, const char* path, uint64_t free_bytes, ajie_dl_progress_t cb, void* user) {
    (void)url; (void)path; (void)free_bytes;
    cb(120 * 1024, 270 * 1024, user);
    return ESP_ERR_INVALID_STATE;
}
void app_transfer_open_wifi_setup(void) {}
const app_desc_t app_transfer = { .title = "传书" };

/* ---- 内存 NVS / In-memory NVS ---- */

typedef struct { char key[32]; uint8_t data[2048]; size_t n; } nvs_item_t;
static nvs_item_t s_nvs[64];
static const char* s_open_ns[8];
static int s_open_n;

esp_err_t nvs_open(const char* ns, int mode, nvs_handle_t* h) { (void)mode; s_open_ns[s_open_n % 8] = ns; *h = (nvs_handle_t)(s_open_n++ % 8); return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }
static nvs_item_t* item(nvs_handle_t h, const char* k, bool create) {
    char key[32];
    snprintf(key, sizeof(key), "%s/%s", s_open_ns[h], k);
    for (int i = 0; i < 64; i++) if (!strcmp(s_nvs[i].key, key)) return &s_nvs[i];
    if (!create) return NULL;
    for (int i = 0; i < 64; i++) if (!s_nvs[i].key[0]) { snprintf(s_nvs[i].key, sizeof(s_nvs[i].key), "%s", key); return &s_nvs[i]; }
    return NULL;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char* k, void* v, size_t* n) {
    nvs_item_t* it = item(h, k, false);
    if (!it) return ESP_ERR_NOT_FOUND;
    if (v) { if (*n < it->n) return ESP_FAIL; memcpy(v, it->data, it->n); }
    *n = it->n;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char* k, const void* v, size_t n) {
    nvs_item_t* it = item(h, k, true);
    if (!it || n > sizeof(it->data)) return ESP_FAIL;
    memcpy(it->data, v, n); it->n = n; return ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t h, const char* k, uint8_t* v) { size_t n = 1; return nvs_get_blob(h, k, v, &n); }
esp_err_t nvs_set_u8(nvs_handle_t h, const char* k, uint8_t v) { return nvs_set_blob(h, k, &v, 1); }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
esp_err_t nvs_erase_all(nvs_handle_t h) { (void)h; return ESP_OK; }

/* ---- 输出 / Output ---- */

static const char* s_dir;

static void save(const char* name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.pgm", s_dir, name);
    FILE* f = fopen(path, "wb");
    fprintf(f, "P5\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) {
        uint8_t v = s_fb[i] & 0xF0;
        fputc(v | (v >> 4), f);
    }
    fclose(f);
    printf("wrote %s\n", path);
}

static app_ctx_t s_ctx = { .fb = s_fb, .now_ms = 100000 };
extern const app_desc_t app_ajie_words;
#define APP (&app_ajie_words)

static app_redraw_t gesture(ui_gesture_type_t type, int x, int y) {
    ui_gesture_event_t ev = { .type = type, .x0 = (uint16_t)x, .y0 = (uint16_t)y, .x = (uint16_t)x, .y = (uint16_t)y };
    s_ctx.request_app = NULL;
    s_ctx.request_return = false;
    return APP->on_gesture(&s_ctx, &ev);
}
// 先画一遍记命中区，再点。/ Render first so hit areas are current, then tap.
static app_redraw_t tap(int x, int y) { APP->render(&s_ctx, s_fb); return gesture(UI_GESTURE_TAP, x, y); }
static void shot(const char* name) { APP->render(&s_ctx, s_fb); save(name); }

static void self_test(void) {
    char line[] = "abandon\t\xC9\x99\xCB\x88" "b\xC3\xA6nd\xC9\x99n\tvt. \xE6\x94\xBE\xE5\xBC\x83\\nn. x\tHe abandoned the car.";
    ajw_card_t c;
    if (!ajw_parse_line(line, &c) || strcmp(c.word, "abandon") || strcmp(c.phon, "e'baenden") || !strchr(c.mean, '\n') ||
        strcmp(c.note, "He abandoned the car.")) {
        fprintf(stderr, "parse self-test failed: [%s] [%s] [%s] [%s]\n", c.word, c.phon, c.mean, c.note);
        exit(1);
    }
    char two[] = "hello\t\xE4\xBD\xA0\xE5\xA5\xBD";
    if (!ajw_parse_line(two, &c) || c.phon[0] || strcmp(c.mean, "\xE4\xBD\xA0\xE5\xA5\xBD")) { fprintf(stderr, "2-col failed\n"); exit(1); }
    if (!ajw_spell_equal(" Abandon ", "abandon") || ajw_spell_equal("aband", "abandon")) { fprintf(stderr, "spell failed\n"); exit(1); }
    // 日语：假名读音不做 IPA 转换；片假名当平假名比较；提示补一个假名。/ Japanese reading, comparison and hint.
    char jl[] = "\xE9\x9D\x92\xE3\x81\x84\t\xE3\x81\x82\xE3\x81\x8A\xE3\x81\x84 aoi\tadj. blue";  // 青い	あおい aoi
    char rd[64], hint[64];
    if (!ajw_parse_line(jl, &c) || strcmp(c.phon, "\xE3\x81\x82\xE3\x81\x8A\xE3\x81\x84 aoi") || strcmp(ajw_romaji(&c), "aoi")) {
        fprintf(stderr, "ja parse failed: [%s]\n", c.phon); exit(1);
    }
    ajw_reading(&c, rd, sizeof(rd));
    ajw_kana_hint("\xE3\x81\x82", rd, hint, sizeof(hint));  // あ → あお
    if (strcmp(rd, "\xE3\x81\x82\xE3\x81\x8A\xE3\x81\x84") || !ajw_kana_equal("\xE3\x82\xA2\xE3\x82\xAA\xE3\x82\xA4", rd) ||
        ajw_kana_equal("\xE3\x81\x82\xE3\x81\x8A", rd) || ajw_kana_count(rd) != 3 || strcmp(hint, "\xE3\x81\x82\xE3\x81\x8A") ||
        ajw_all_kana(c.word) || !ajw_all_kana(rd) || !ajw_kana_equal("\xE3\x81\x8F", "\xEF\xBD\x9E\xE3\x81\x8F")) {
        fprintf(stderr, "ja kana failed: [%s] [%s]\n", rd, hint); exit(1);
    }
    printf("self-test ok\n");
}

int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: preview builtin.ttf outdir sample.tsv\n"); return 2; }
    font_load(argv[1]);
    s_dir = argv[2];
    ajie_prefs_init();
    self_test();

    APP->on_enter(&s_ctx);
    shot("40-words-empty");
    APP->on_exit(&s_ctx);

    // 放一本词书进 TF，再放一本“上传”的（*.words.txt）。/ One book on TF plus one "uploaded" *.words.txt.
    char cmd[1024];
    snprintf(cmd, sizeof(cmd), "mkdir -p '%s' '%s' && cp '%s' '%s/cet4.tsv' && cp '%s' '%s/我的生词.words.txt'", AJW_DIR, AJW_UPLOAD_DIR,
             argv[3], AJW_DIR, argv[3], AJW_UPLOAD_DIR);
    if (system(cmd)) return 1;
    APP->on_enter(&s_ctx);
    shot("41-words-home");
    tap(342, 700);                       // 开始学习 / start
    shot("42-words-front");
    tap(342, 500);                       // 翻面 / flip
    shot("43-words-back");
    for (int i = 0; i < 400 && ajw_session_current() >= 0; i++) {
        tap(342, 500);
        const int k = i % 5;             // 认识、认识、模糊、认识、不认识 / know, know, unsure, know, forgot
        tap(k == 2 ? 342 : k == 4 ? 120 : 560, 1016);
        if (i == 2) shot("43b-words-back-2");
    }
    shot("44-words-done");
    tap(342, 1170);                      // 不点任何东西，回首页 / nothing; go home
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    shot("45-words-home-done");

    // 第二天：昨天学过的词到期。/ Next day: yesterday's words are due.
    s_pmu.unix_sec += 86400u;
    APP->on_exit(&s_ctx);
    APP->on_enter(&s_ctx);
    shot("46-words-home-nextday");

    tap(190, 842);                       // 拼写测验 / spelling
    shot("47-words-spell");
    tap(80, 700); tap(140, 700); tap(200, 700);   // 输入 q w e / type q w e
    tap(570, 1030);                      // 提交 / submit
    shot("47b-words-spell-wrong");
    gesture(UI_GESTURE_SWIPE_R, 300, 600);

    tap(500, 842);                       // 学习设置 / settings
    tap(580, 290);                       // 新词 + / new +
    shot("48-words-settings");
    gesture(UI_GESTURE_SWIPE_R, 300, 600);

    tap(342, 250);                       // 换书 / books
    shot("49-words-books");
    tap(342, 1060);                      // 下载词书 / downloads
    shot("50-words-store-empty");
    snprintf(cmd, sizeof(cmd), "printf '# file\\ttitle\\turl\\ncet6.tsv\\t六级词汇\\thttps://example.invalid/cet6.tsv\\ncet4.tsv\\t四级词汇\\thttps://example.invalid/cet4.tsv\\n' > '%s/sources.cfg'", AJW_DIR);
    if (system(cmd)) return 1;
    APP->on_exit(&s_ctx);
    APP->on_enter(&s_ctx);
    tap(342, 250);
    tap(342, 1060);
    shot("51-words-store");
    tap(342, 210);                       // 下载六级（桩：传一半后取消）/ download cet6 (stub: half then cancel)
    APP->on_tick(&s_ctx);
    shot("52-words-downloading");
    APP->on_exit(&s_ctx);

    // 日语词书：JLPT N5 样本（run.sh 第 4 个参数）。/ Japanese book: the JLPT N5 sample (run.sh argument 4).
    if (argc < 5) return 0;
    snprintf(cmd, sizeof(cmd), "cp '%s' '%s/jlpt-n5.tsv'", argv[4], AJW_DIR);
    if (system(cmd)) return 1;
    ajw_set_current_file("jlpt-n5.tsv");
    APP->on_enter(&s_ctx);
    shot("53-words-ja-home");
    tap(342, 700);                       // 开始学习 / start
    shot("54-words-ja-front");
    tap(342, 500);
    shot("55-words-ja-back");
    for (int i = 0; i < 400 && ajw_session_current() >= 0; i++) {
        tap(342, 500);
        if (i == 6) shot("55b-words-ja-back-2");
        tap(i % 4 == 3 ? 342 : 560, 1016);
    }
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    tap(190, 842);                       // 读音测验 / reading quiz
    shot("56-words-ja-quiz");
    tap(342, 1130); tap(342, 1130);      // 提示两次 / hint twice
    tap(108, 1033);                      // 切片假名 / katakana
    shot("56b-words-ja-quiz-hint");
    for (int i = 0; i < 12; i++) tap(342, 1130);   // 提示到底 / hint to the end
    tap(551, 1130);                      // 提交 / submit
    shot("57-words-ja-quiz-right");
    tap(551, 1130);                      // 下一个 / next
    tap(108, 1033);                      // 回平假名 / back to hiragana
    tap(40 + 61 + 27, 586 + 37);         // か
    tap(264, 1033);                      // ゛ → が
    tap(40 + 3 * 61 + 27, 586 + 2 * 82 + 37);  // つ
    tap(576, 1033);                      // 小 → っ
    tap(40 + 9 * 61 + 27, 586 + 3 * 82 + 37);  // ー
    tap(551, 1130);                      // 提交 / submit
    shot("57b-words-ja-quiz-wrong");
    gesture(UI_GESTURE_SWIPE_R, 300, 600);
    tap(342, 250);                       // 换书 / books
    shot("58-words-ja-books");
    tap(342, 1060);                      // 下载词书（默认日语分区）/ downloads (Japanese section by default)
    shot("59-words-ja-store");
    tap(185, 212);                       // 英语分区 / English section
    shot("59b-words-store-en");
    APP->on_exit(&s_ctx);
    return 0;
}
