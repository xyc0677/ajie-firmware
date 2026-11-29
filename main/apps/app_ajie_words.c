/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 背单词：首页（当前词书、今日新词/待复习/连续天数、开始学习）、单词卡（正面单词与音标，点一下翻面
 * 看释义例句，“不认识/模糊/认识”三键驱动 SM-2）、拼写测验（看释义用屏幕键盘拼写，拼错的词今天再复习）、
 * 词书列表、学习设置（每日新词数、复习上限、重置进度）、下载词书（英语 / 日语两个分区，多线路，带进度和取消）。
 * 日语词书：卡片显示假名读音和罗马字，测验改成五十音假名键盘按读音输入（可切平/片假名，带浊音、半浊音、小写）；
 * 内置字库只有假名和 GB2312 一级汉字，系统字体是内置而阅读字体在 TF 卡上时，日文单词和例句用阅读字体画。
 * 词书放 TF 卡 /sdcard/words 文件夹（.tsv），也可以在传书网页「图书」里上传 .tsv（网页改名为 *.words.txt，进本页时搬过来）。
 * 引擎见 ajie_words.h。
 *
 * AJie words: home (current book, today's new/due/streak, start), word cards (word and phonetic on the
 * front, tap to flip for meaning and example; Forgot/Unsure/Know drive SM-2), a spelling quiz (type the
 * word for its meaning on an on-screen keyboard; misspelled words are due today), the book list,
 * study settings (daily new words, review cap, reset) and book downloads (English / Japanese sections,
 * mirrors, progress, cancel). Japanese books show the kana reading and romaji, and the quiz types the
 * reading on a gojuon kana keyboard (hiragana/katakana, voiced, semi-voiced and small kana); the built-in
 * font has only kana and GB2312 level-1 Hanzi, so with a built-in system font and a TF reading font the
 * Japanese word and example are drawn in the reading font.
 * Books live in the /sdcard/words folder (.tsv) or are uploaded as .tsv in the transfer page's Books tab (the page
 * renames them to *.words.txt; entering this app moves them in). Engine: ajie_words.h.
 *
 * 冻结：只在用户点按时联网，离页取消下载并断网；点按在抬手时生效；render 只画图并记命中区，读卡在手势里做。
 * Frozen: Network only on taps, leaving cancels and disconnects; taps act on release; render paints and
 * records hit areas only, card reads happen in gesture handlers.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ajie_net.h"
#include "ajie_session.h"
#include "ajie_ui.h"
#include "ajie_words.h"
#include "app.h"
#include "app_transfer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_sd.h"
#include "ttf_font.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ajie_common.h"

static const char* TAG = "ajie_words_app";

extern const app_desc_t app_transfer;

/* ---- 下载线路 / Download sources ---- */

// 词书托管位置（GitHub 仓库 "owner/repo" 与标签），文件放在仓库的 words/ 下；留空则只用 TF 卡上的 sources.cfg。
// Word book hosting (GitHub "owner/repo" and tag), files under words/; empty means only the TF sources.cfg.
#ifndef AJW_DL_REPO
#define AJW_DL_REPO "xyc0677/ajie-words"
#endif
#ifndef AJW_DL_REF
#define AJW_DL_REF "v2"
#endif
#define SOURCES_CFG AJW_DIR "/sources.cfg"
#define DL_MAX 24
#define DL_URLS 3

enum { LANG_EN = 0, LANG_JA = 1, LANGS };
typedef struct { const char* file; const char* title; int kb; uint8_t lang; } cat_t;
// 英语：tools/gen_word_books.py 从 ECDICT（MIT）生成；日语：tools/gen_word_books_ja.py 从 JLPT 词表与 JMdict 生成（CC BY-SA 4.0）。
// English: tools/gen_word_books.py from ECDICT (MIT); Japanese: tools/gen_word_books_ja.py from JLPT lists and JMdict (CC BY-SA 4.0).
static const cat_t k_cat[] = {
    { "cet4.tsv", "四级词汇", 270, LANG_EN }, { "cet6.tsv", "六级词汇", 366, LANG_EN }, { "kaoyan.tsv", "考研词汇", 332, LANG_EN },
    { "ielts.tsv", "雅思词汇", 346, LANG_EN }, { "toefl.tsv", "托福词汇", 446, LANG_EN }, { "gre.tsv", "GRE 词汇", 467, LANG_EN },
    { "gaokao.tsv", "高考词汇", 259, LANG_EN }, { "zhongkao.tsv", "中考词汇", 123, LANG_EN },
    { "jlpt-n5.tsv", "JLPT N5（英释）", 89, LANG_JA }, { "jlpt-n4.tsv", "JLPT N4（英释）", 85, LANG_JA },
    { "jlpt-n3.tsv", "JLPT N3（英释）", 292, LANG_JA }, { "jlpt-n2.tsv", "JLPT N2（英释）", 248, LANG_JA },
    { "jlpt-n1.tsv", "JLPT N1（英释）", 363, LANG_JA },
};
static const char* const k_lang_src[LANGS] = { "ECDICT", "JLPT 词表 · CC BY-SA" };
static const char* const k_lang_tab[LANGS] = { "英语", "日语" };

typedef struct {
    char file[48];
    char title[48];
    int kb;
    uint8_t lang;
    char url[DL_URLS][200];
} dl_t;

/* ---- 页面状态 / Page state ---- */

typedef enum { V_HOME, V_STUDY, V_DONE, V_BOOKS, V_SETTINGS, V_SPELL, V_STORE, V_NO_WIFI, V_CONNECTING, V_DOWNLOAD } view_t;

enum {
    ID_NONE = 0, ID_BOOK, ID_START, ID_SPELL, ID_SETTINGS, ID_STORE, ID_FLIP, ID_FORGOT, ID_UNSURE, ID_KNOW,
    ID_EXTRA, ID_HOME, ID_NEW_M, ID_NEW_P, ID_REV_M, ID_REV_P, ID_RESET, ID_DEL, ID_HINT, ID_SUBMIT, ID_MAIN,
    ID_KANA_MODE, ID_DAKU, ID_HANDAKU, ID_SMALL, ID_TAB0,
    ID_KEY0 = 100, ID_BOOK0 = 200, ID_DL0 = 300,
};

typedef struct { EpdRect r; int16_t id; } hit_t;
#define HITS 72
static hit_t s_hits[HITS];
static int s_hit_n;

static view_t s_view;
static char s_msg[96];
static ajw_card_t* s_card;          ///< PSRAM
static ajw_book_info_t* s_books;    ///< PSRAM
static int s_book_n, s_book_page;
static dl_t* s_dl;                  ///< PSRAM
static int s_dl_n;
static bool s_dl_have[DL_MAX];
static int s_cur = -1;              ///< 卡片上的词 / Word on the card
static bool s_flipped;
static int s_session_total;
static bool s_confirm_reset;
static int s_day;
static int64_t s_check_ms;

// 拼写 / Spelling
static int s_sp_idx = -1;
static char s_typed[72];
static int s_sp_state;              ///< 0 输入中 1 对 2 错 / 0 typing, 1 right, 2 wrong
static int s_sp_ok, s_sp_n;
static const char k_keys[] = "qwertyuiopasdfghjklzxcvbnm-'";
#define KEYS ((int)sizeof(k_keys) - 1)
static bool s_kata;                 ///< 假名键盘是片假名 / Kana keyboard shows katakana
static char s_reading[96];          ///< 测验词的读音 / Reading of the quiz word

// 五十音键盘：10 列（あ か さ た な は ま や ら わ）× 5 行（a i u e o），0 = 空格子。
// Gojuon keyboard: 10 columns (a ka sa ta na ha ma ya ra wa) by 5 rows (a i u e o); 0 = empty cell.
#define KANA_COLS 10
#define KANA_ROWS 5
static const uint16_t k_kana[KANA_COLS][KANA_ROWS] = {
    { 0x3042, 0x3044, 0x3046, 0x3048, 0x304A }, { 0x304B, 0x304D, 0x304F, 0x3051, 0x3053 },
    { 0x3055, 0x3057, 0x3059, 0x305B, 0x305D }, { 0x305F, 0x3061, 0x3064, 0x3066, 0x3068 },
    { 0x306A, 0x306B, 0x306C, 0x306D, 0x306E }, { 0x306F, 0x3072, 0x3075, 0x3078, 0x307B },
    { 0x307E, 0x307F, 0x3080, 0x3081, 0x3082 }, { 0x3084, 0, 0x3086, 0, 0x3088 },
    { 0x3089, 0x308A, 0x308B, 0x308C, 0x308D }, { 0x308F, 0x3092, 0x3093, 0x30FC, 0 },
};
#define KANA_KEYS (KANA_COLS * KANA_ROWS)

// 下载 / Download
static int s_sel = -1;
static uint64_t s_free;
static volatile uint64_t s_done, s_total;
static volatile int s_mirror;
static volatile bool s_cancel, s_finished, s_quit, s_start;
static volatile esp_err_t s_result;
static bool s_net;
static TaskHandle_t s_task;
static int s_drawn_pct;
static int s_store_lang;            ///< 下载页当前分区 / Download page section
static int s_store_page;
#define STORE_PER_PAGE 8

static int store_count(void) {
    int n = 0;
    for (int i = 0; i < s_dl_n; i++) n += s_dl[i].lang == s_store_lang;
    return n;
}
static int64_t s_drawn_ms;

#define BOOKS_PER_PAGE 5
#define CARD_Y (AJ_BODY_TOP + 10)
#define CARD_H 760
#define BTN_Y (CARD_Y + CARD_H + 24)
#define BTN_H 124
#define SP_INPUT_Y (AJ_BODY_TOP + 330)
#define SP_INPUT_H 110
#define KEY_Y (SP_INPUT_Y + SP_INPUT_H + 64)
#define KEY_H 92
#define KEY_GAP 10
// 日语测验布局：题卡矮一点，假名键盘 6 行。/ Japanese quiz layout: shorter prompt card, 6 keyboard rows.
#define JA_CARD_H 250
#define JA_INPUT_Y (CARD_Y + JA_CARD_H + 14)
#define JA_INPUT_H 96
#define JA_KEY_Y (JA_INPUT_Y + JA_INPUT_H + 54)
#define JA_KEY_H 74
#define JA_KEY_GAP 8
#define JA_KEY_W 55
#define JA_KEY_XGAP 6

static void* ps_alloc(size_t n) {
    void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}

static void hit(EpdRect r, int id) {
    if (s_hit_n < HITS) s_hits[s_hit_n++] = (hit_t){ r, (int16_t)id };
}

static int hit_at(int x, int y) {
    for (int i = s_hit_n - 1; i >= 0; i--)
        if (ui_rect_hit(s_hits[i].r, (uint16_t)x, (uint16_t)y)) return s_hits[i].id;
    return ID_NONE;
}

static int shade(void) { return aj_style() == 0 ? 6 : 0; }

static bool ja(void) { return ajw_is_japanese(); }

// 日文字形：系统字体是内置（只有 GB2312 一级汉字）而阅读字体在 TF 卡上时，改用阅读字体（缺字它会再回退到内置）。
// Japanese glyphs: with the built-in system font (GB2312 level-1 Hanzi only) and a TF reading font, draw with
// the reading font (which itself falls back to built-in for missing glyphs).
typedef struct { ttf_scope_t sc; bool on; } jp_font_t;
static void jp_font_begin(jp_font_t* f) {
    f->on = ja() && ttf_slot_is_builtin(TTF_SLOT_SYS) && ttf_slot_ready(TTF_SLOT_READ) && !ttf_slot_is_builtin(TTF_SLOT_READ);
    if (f->on) ttf_scope_begin(&f->sc, TTF_SLOT_READ);
}
static void jp_font_end(jp_font_t* f) {
    if (f->on) ttf_scope_end(&f->sc);
    f->on = false;
}

/* ---- UTF-8 小工具 / UTF-8 helpers ---- */

static int u8_last(const char* s, size_t* at) {
    size_t n = strlen(s);
    if (!n) return 0;
    size_t i = n - 1;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
    *at = i;
    const unsigned char* p = (const unsigned char*)s + i;
    if (p[0] >= 0xE0) return ((p[0] & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63);
    if (p[0] >= 0xC0) return ((p[0] & 31) << 6) | (p[1] & 63);
    return p[0];
}

static void u8_put(char* out, int c) {
    if (c < 0x80) { out[0] = (char)c; out[1] = 0; return; }
    if (c < 0x800) { out[0] = (char)(0xC0 | (c >> 6)); out[1] = (char)(0x80 | (c & 63)); out[2] = 0; return; }
    out[0] = (char)(0xE0 | (c >> 12)); out[1] = (char)(0x80 | ((c >> 6) & 63)); out[2] = (char)(0x80 | (c & 63)); out[3] = 0;
}

// 平假名键位按当前模式出字（片假名 = +0x60，ー 不变）。/ A hiragana key in the current mode (katakana = +0x60).
static int kana_out(int c) { return s_kata && c >= 0x3041 && c <= 0x3096 ? c + 0x60 : c; }

// 改最后一个假名：浊音 / 半浊音 / 小写，再按一次还原。/ Modify the last kana: voiced, semi-voiced or small; again to undo.
static int kana_modify(int c, int id) {
    const int off = c >= 0x30A1 && c <= 0x30F6 ? 0x60 : 0;
    const int h = c - off;
    int r = h;
    if (id == ID_DAKU) {
        if (h >= 0x304B && h <= 0x3062) r = (h - 0x304B) % 2 == 0 ? h + 1 : h - 1;          // か…ぢ
        else if (h >= 0x3064 && h <= 0x3069) r = (h - 0x3064) % 2 == 0 ? h + 1 : h - 1;     // つ…ど
        else if (h >= 0x306F && h <= 0x307D) { const int b = h - (h - 0x306F) % 3; r = h == b + 1 ? b : b + 1; }  // は行
        else if (h == 0x3046) r = 0x3094;  // う → ゔ
        else if (h == 0x3094) r = 0x3046;
    } else if (id == ID_HANDAKU) {
        if (h >= 0x306F && h <= 0x307D) { const int b = h - (h - 0x306F) % 3; r = h == b + 2 ? b : b + 2; }
    } else if (id == ID_SMALL) {
        static const uint16_t k_pair[][2] = {
            { 0x3042, 0x3041 }, { 0x3044, 0x3043 }, { 0x3046, 0x3045 }, { 0x3048, 0x3047 }, { 0x304A, 0x3049 },
            { 0x3064, 0x3063 }, { 0x3084, 0x3083 }, { 0x3086, 0x3085 }, { 0x3088, 0x3087 }, { 0x308F, 0x308E },
        };
        for (size_t i = 0; i < sizeof(k_pair) / sizeof(k_pair[0]); i++) {
            if (h == k_pair[i][0]) { r = k_pair[i][1]; break; }
            if (h == k_pair[i][1]) { r = k_pair[i][0]; break; }
        }
    }
    return r == h ? c : r + off;
}

/* ---- 数据 / Data ---- */

static void refresh_books(void) {
    s_book_n = s_books ? ajw_list_books(s_books, AJW_MAX_BOOKS) : 0;
    if (s_book_page * BOOKS_PER_PAGE >= s_book_n) s_book_page = 0;
}

// 打开当前词书；没设或打不开就用第一本。/ Open the current book, else the first one.
static void open_current(void) {
    refresh_books();
    const char* cur = ajw_current_file();
    if (cur[0] && ajw_open(cur)) return;
    for (int i = 0; i < s_book_n; i++)
        if (ajw_open(s_books[i].file)) { ajw_set_current_file(s_books[i].file); return; }
}

static void load_card(int idx) {
    s_cur = idx;
    s_flipped = false;
    if (idx < 0 || !s_card || !ajw_read(idx, s_card)) {
        if (s_card) memset(s_card, 0, sizeof(*s_card));
        if (idx >= 0 && s_card) snprintf(s_card->word, sizeof(s_card->word), "?");
    }
}

static void build_sources(void) {
    s_dl_n = 0;
    if (!s_dl) return;
    if (AJW_DL_REPO[0]) {
        for (int i = 0; i < (int)(sizeof(k_cat) / sizeof(k_cat[0])) && s_dl_n < DL_MAX; i++) {
            dl_t* d = &s_dl[s_dl_n++];
            memset(d, 0, sizeof(*d));
            snprintf(d->file, sizeof(d->file), "%s", k_cat[i].file);
            snprintf(d->title, sizeof(d->title), "%s", k_cat[i].title);
            d->kb = k_cat[i].kb;
            d->lang = k_cat[i].lang;
            // 国内访问 GitHub 慢，jsDelivr 放前面。/ GitHub is slow from mainland China; jsDelivr first.
            snprintf(d->url[0], sizeof(d->url[0]), "https://cdn.jsdelivr.net/gh/%s@%s/words/%s", AJW_DL_REPO, AJW_DL_REF, k_cat[i].file);
            snprintf(d->url[1], sizeof(d->url[1]), "https://fastly.jsdelivr.net/gh/%s@%s/words/%s", AJW_DL_REPO, AJW_DL_REF, k_cat[i].file);
            snprintf(d->url[2], sizeof(d->url[2]), "https://raw.githubusercontent.com/%s/%s/words/%s", AJW_DL_REPO, AJW_DL_REF, k_cat[i].file);
        }
    }
    // TF 卡上的 sources.cfg：每行 文件名\t书名\t网址[\t备用网址…]，# 开头是注释；文件名以 jlpt 或 ja- 开头的放日语分区。
    // sources.cfg on TF: one "file\ttitle\turl[\tmirror...]" per line; '#' starts a comment; files named
    // jlpt* or ja-* go to the Japanese section.
    FILE* f = fopen(SOURCES_CFG, "rb");
    if (!f) return;
    char* line = ps_alloc(800);
    while (line && s_dl_n < DL_MAX && fgets(line, 800, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '#' || !line[0]) continue;
        char* col[2 + DL_URLS] = { line };
        int nc = 1;
        for (char* p = line; *p && nc < 2 + DL_URLS; p++)
            if (*p == '\t') { *p = 0; col[nc++] = p + 1; }
        if (nc < 3 || strchr(col[0], '/') || col[0][0] == '.' || strncmp(col[2], "https://", 8)) continue;
        dl_t* d = &s_dl[s_dl_n++];
        memset(d, 0, sizeof(*d));
        snprintf(d->file, sizeof(d->file), "%s", col[0]);
        snprintf(d->title, sizeof(d->title), "%s", col[1]);
        d->lang = !strncasecmp(col[0], "jlpt", 4) || !strncasecmp(col[0], "ja-", 3) || !strncasecmp(col[0], "ja_", 3) ? LANG_JA : LANG_EN;
        for (int u = 0; u + 2 < nc && u < DL_URLS; u++) snprintf(d->url[u], sizeof(d->url[u]), "%s", col[2 + u]);
    }
    free(line);
    fclose(f);
}

static void refresh_have(void) {
    struct stat st;
    for (int i = 0; i < s_dl_n; i++) {
        char p[128];
        snprintf(p, sizeof(p), AJW_DIR "/%s", s_dl[i].file);
        s_dl_have[i] = stat(p, &st) == 0 && st.st_size > 0;
    }
}

/* ---- 下载工作任务 / Download worker ---- */

static bool on_progress(uint64_t done, uint64_t total, void* user) {
    (void)user;
    s_done = done;
    s_total = total;
    return !s_cancel;
}

static void worker(void* arg) {
    (void)arg;
    while (!s_quit) {
        if (!s_start) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        s_start = false;
        const dl_t* d = &s_dl[s_sel];
        char p[128];
        snprintf(p, sizeof(p), AJW_DIR "/%s", d->file);
        mkdir(AJW_DIR, 0775);
        esp_err_t err = ESP_FAIL;
        for (int m = 0; m < DL_URLS && d->url[m][0] && !s_cancel; m++) {
            s_mirror = m;
            s_done = 0;
            err = ajie_https_download(d->url[m], p, s_free, on_progress, NULL);
            if (err == ESP_OK || err == ESP_ERR_INVALID_STATE || err == ESP_ERR_NO_MEM) break;
            ESP_LOGW(TAG, "mirror %d failed: %s", m, esp_err_to_name(err));
        }
        if (s_cancel && err != ESP_OK) err = ESP_ERR_INVALID_STATE;
        s_result = err;
        s_finished = true;
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

static void stop_net(void) {
    s_quit = true;
    s_cancel = true;
    s_start = false;
    // 等工作任务收尾（最多 20 秒）再断网。/ Wait for the worker (up to 20 s) before disconnecting.
    for (int i = 0; i < 200 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (s_net) ajie_session_end();
    s_net = false;
}

static void begin_download(int i) {
    read_pico_sd_info_t sd = { 0 };
    read_pico_sd_get_info(&sd);
    if (!sd.mounted) { snprintf(s_msg, sizeof(s_msg), "没有 TF 卡，词书要存在卡上"); return; }
    if (sd.free_bytes < 4u * 1024u * 1024u) { snprintf(s_msg, sizeof(s_msg), "TF 卡空间不足"); return; }
    s_free = sd.free_bytes;
    s_sel = i;
    s_msg[0] = 0;
    s_cancel = s_finished = s_start = s_quit = false;
    s_done = s_total = 0;
    s_mirror = 0;
    if (!s_net) {
        aj_net_state_t n = ajie_session_begin();
        if (n == AJ_NET_NO_WIFI) { s_view = V_NO_WIFI; return; }
        if (n == AJ_NET_FAILED) { snprintf(s_msg, sizeof(s_msg), "无法启动 Wi-Fi，稍后再试"); ajie_session_end(); return; }
        s_net = true;
    }
    s_view = V_CONNECTING;
}

/* ---- 绘制 / Drawing ---- */

static void center_note(uint8_t* fb, int cy, aj_icon_t icon, const char* title, const char* sub) {
    aj_icon(fb, (AJ_W - 64) / 2, cy, icon, 64, AJ_INK, AJ_WHITE);
    aj_text_center_t(fb, AJ_W / 2, cy + 96, AJ_PX_H2, title, true, AJ_T_INK, 15);
    if (sub) aj_text_center_t(fb, AJ_W / 2, cy + 156, AJ_PX_SMALL, sub, false, AJ_T_INK, 15);
}

static void button(uint8_t* fb, EpdRect r, const char* label, bool primary, int id) {
    aj_button(fb, r, label, primary);
    hit(r, id);
}

// 单词按宽度挑字号。/ Pick the word size to fit the width.
static int word_px(const char* w, int start, int maxw) {
    int px = start;
    while (px > 40 && aj_text_w(px, w, true) > maxw) px -= 8;
    return px;
}

// 进度条：3px 框 + 实心填充，纯黑白（dark 为黑底上反白）。/ Meter: 3px frame and solid fill, black and white only.
static void meter(uint8_t* fb, EpdRect r, int num, int den, bool dark) {
    const uint8_t fg = dark ? AJ_WHITE : AJ_INK, bg = dark ? AJ_INK : AJ_WHITE;
    aj_fill(fb, r, fg);
    aj_fill(fb, (EpdRect){ r.x + 3, r.y + 3, r.width - 6, r.height - 6 }, bg);
    const int w = den > 0 ? (int)((int64_t)(r.width - 10) * (num < den ? num : den) / den) : 0;
    if (w > 0) aj_fill(fb, (EpdRect){ r.x + 5, r.y + 5, w, r.height - 10 }, fg);
}

static void draw_tag(uint8_t* fb, int x, int y, const char* t) {
    const int w = aj_text_w(AJ_PX_TINY, t, true) + 24;
    aj_fill(fb, (EpdRect){ x, y, w, 40 }, AJ_INK);
    aj_text_t(fb, x + 12, y + 5, AJ_PX_TINY, t, true, 15, 0);
}

static void render_home(uint8_t* fb) {
    if (!ajw_is_open()) {
        center_note(fb, 360, AJ_ICON_LIBRARY, "还没有词书", "传书网页「图书」里上传 .tsv");
        button(fb, (EpdRect){ AJ_MARGIN, 640, AJ_W - 2 * AJ_MARGIN, 110 }, "下载词书", true, ID_STORE);
        if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, 790, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);
        return;
    }
    const int sh = shade();
    // 当前词书（黑卡，点了换书）。/ Current book (dark card; tap to switch).
    EpdRect b = { AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, 210 };
    aj_card_dark(fb, b);
    hit(b, ID_BOOK);
    const int x = b.x + 28, xr = b.x + b.width - sh - 28;
    aj_text_right_t(fb, xr, b.y + 34, AJ_PX_TINY, "换书", true, 15, 0);
    aj_text_fit_t(fb, x, b.y + 26, xr - 90 - x, AJ_PX_H2, ajw_title(), true, 15, 0);
    char line[96];
    const int total = ajw_count(), seen = ajw_seen_count();
    snprintf(line, sizeof(line), "已学 %d / %d · 熟词 %d", seen, total, ajw_mature_count());
    aj_text_t(fb, x, b.y + 90, AJ_PX_SMALL, line, false, 15, 0);
    meter(fb, (EpdRect){ x, b.y + 146, xr - x, 22 }, seen, total, true);

    // 今日三格。/ Today's three cells.
    ajw_stats_t st;
    ajw_stats_get(&st);
    EpdRect t = { AJ_MARGIN, b.y + b.height + 22, AJ_W - 2 * AJ_MARGIN, 220 };
    aj_card(fb, t);
    const int cw = (t.width - sh) / 3;
    char v[3][24], sub[3][32];
    snprintf(v[0], sizeof(v[0]), "%d", st.new_today);
    snprintf(sub[0], sizeof(sub[0]), "目标 %d", ajw_new_per_day());
    snprintf(v[1], sizeof(v[1]), "%d", ajw_due_count());
    snprintf(sub[1], sizeof(sub[1]), "已复习 %d", st.rev_today);
    snprintf(v[2], sizeof(v[2]), "%d", st.streak);
    snprintf(sub[2], sizeof(sub[2]), "最长 %d 天", st.best);
    static const char* const k_lab[3] = { "今日新词", "待复习", "连续天数" };
    for (int i = 0; i < 3; i++) {
        const int cx = t.x + cw * i + cw / 2;
        if (i) aj_fill(fb, (EpdRect){ t.x + cw * i, t.y + 28, 2, t.height - sh - 56 }, AJ_INK);
        aj_text_center_t(fb, cx, t.y + 24, AJ_PX_TINY, k_lab[i], true, AJ_T_INK, 15);
        aj_text_center_t(fb, cx, t.y + 64, 72, v[i], true, AJ_T_INK, 15);
        aj_text_center_t(fb, cx, t.y + 156, AJ_PX_TINY, sub[i], false, AJ_T_INK, 15);
    }

    const int plan = ajw_plan_count();
    char go[48];
    if (plan > 0) snprintf(go, sizeof(go), "开始学习 · %d 张", plan);
    else snprintf(go, sizeof(go), "%s", ajw_new_left() > 0 ? "今日完成 · 再学一组" : "这本词书学完了");
    const int gy = t.y + t.height + 24;
    button(fb, (EpdRect){ AJ_MARGIN, gy, AJ_W - 2 * AJ_MARGIN, 120 }, go, true, plan > 0 || ajw_new_left() > 0 ? ID_START : ID_NONE);
    const int hw = (AJ_W - 2 * AJ_MARGIN - 18) / 2;
    button(fb, (EpdRect){ AJ_MARGIN, gy + 144, hw, 100 }, ja() ? "读音测验" : "拼写测验", false, ID_SPELL);
    button(fb, (EpdRect){ AJ_MARGIN + hw + 18, gy + 144, hw, 100 }, "学习设置", false, ID_SETTINGS);
    const char* foot = s_msg[0] ? s_msg : NULL;
    char days[48];
    if (!foot) {
        if (!st.clock_ok) foot = "还没对时，日期按上次学习算";
        else { snprintf(days, sizeof(days), "累计学习 %d 天", st.days); foot = days; }
    }
    aj_text_center_t(fb, AJ_W / 2, gy + 290, AJ_PX_SMALL, foot, s_msg[0] != 0, AJ_T_INK, 15);
}

// 音标行：英语 "/ipa/"；日语 "かな  romaji"，单词本身就是假名时只写罗马字。
// Phonetic line: English "/ipa/"; Japanese "kana  romaji", romaji only when the word is already kana.
static void phon_line(const ajw_card_t* k, char* out, size_t n) {
    out[0] = 0;
    if (!k->phon[0]) return;
    if (!ajw_has_kana(k->phon)) { snprintf(out, n, "/%s/", k->phon); return; }
    char rd[96];
    ajw_reading(k, rd, sizeof(rd));
    const char* ro = ajw_romaji(k);
    if (!strcmp(rd, k->word)) snprintf(out, n, "%s", ro);
    else if (ro[0]) snprintf(out, n, "%s  %s", rd, ro);
    else snprintf(out, n, "%s", rd);
}

static void render_study(uint8_t* fb) {
    const int sh = shade();
    EpdRect c = { AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, CARD_H };
    aj_card(fb, c);
    hit(c, ID_FLIP);
    const int x = c.x + 32, w = c.width - sh - 64;
    const ajw_card_t* k = s_card;
    char ph[200];
    phon_line(k, ph, sizeof(ph));
    jp_font_t jf;
    if (!s_flipped) {
        draw_tag(fb, c.x + 24, c.y + 24, ajw_session_current_is_new() ? "新词" : "复习");
        jp_font_begin(&jf);
        const int px = word_px(k->word, 104, w);
        const int ww = aj_text_w(px, k->word, true);
        aj_text_fit_t(fb, x + (w - (ww < w ? ww : w)) / 2, c.y + 250, w, px, k->word, true, AJ_T_INK, 15);
        if (ph[0]) {
            const int pw = aj_text_w(AJ_PX_H2, ph, false);
            aj_text_fit_t(fb, x + (w - (pw < w ? pw : w)) / 2, c.y + 250 + px + 40, w, AJ_PX_H2, ph, false, AJ_T_INK, 15);
        }
        jp_font_end(&jf);
        aj_text_center_t(fb, c.x + (c.width - sh) / 2, c.y + c.height - sh - 70, AJ_PX_TINY, "点卡片翻面", false, AJ_T_INK, 15);
        button(fb, (EpdRect){ AJ_MARGIN, BTN_Y, AJ_W - 2 * AJ_MARGIN, BTN_H }, "显示释义", true, ID_FLIP);
        return;
    }
    jp_font_begin(&jf);
    const int px = word_px(k->word, 64, w);
    aj_text_fit_t(fb, x, c.y + 28, w, px, k->word, true, AJ_T_INK, 15);
    int y = c.y + 28 + px + 14;
    if (ph[0]) { aj_text_fit_t(fb, x, y, w, AJ_PX_SMALL, ph, false, AJ_T_INK, 15); y += AJ_PX_SMALL + 20; }
    jp_font_end(&jf);
    aj_fill(fb, (EpdRect){ x, y, w, 3 }, AJ_INK);
    y += 24;
    const int bottom = c.y + c.height - sh - 24;
    const int mean_lines = k->note[0] ? 7 : 10;
    y = aj_text_wrap_t(fb, x, y, w, AJ_PX_BODY + 4, 52, k->mean[0] ? k->mean : "（没有释义）", mean_lines, false, AJ_T_INK, 15);
    if (k->note[0] && y + 60 < bottom) {
        y += 16;
        draw_tag(fb, x, y, "例句");
        y += 56;
        const int lines = (bottom - y) / 40;
        jp_font_begin(&jf);
        if (lines > 0) aj_text_wrap_t(fb, x, y, w, AJ_PX_SMALL, 40, k->note, lines > 5 ? 5 : lines, false, AJ_T_INK, 15);
        jp_font_end(&jf);
    }
    const int gap = 16, bw = (AJ_W - 2 * AJ_MARGIN - 2 * gap) / 3;
    button(fb, (EpdRect){ AJ_MARGIN, BTN_Y, bw, BTN_H }, "不认识", false, ID_FORGOT);
    button(fb, (EpdRect){ AJ_MARGIN + bw + gap, BTN_Y, bw, BTN_H }, "模糊", false, ID_UNSURE);
    button(fb, (EpdRect){ AJ_MARGIN + 2 * (bw + gap), BTN_Y, bw, BTN_H }, "认识", true, ID_KNOW);
}

static void render_done(uint8_t* fb) {
    ajw_stats_t st;
    ajw_stats_get(&st);
    const bool all = ajw_plan_count() == 0;
    center_note(fb, 300, AJ_ICON_CHECK, all ? "今日完成" : "这组学完了", NULL);
    char line[96];
    snprintf(line, sizeof(line), "本组 %d 张 · 今日新学 %d · 复习 %d", ajw_session_done(), st.new_today, st.rev_today);
    aj_text_center_t(fb, AJ_W / 2, 470, AJ_PX_SMALL, line, false, AJ_T_INK, 15);
    snprintf(line, sizeof(line), "连续 %d 天", st.streak);
    aj_text_center_t(fb, AJ_W / 2, 530, AJ_PX_H2, line, true, AJ_T_INK, 15);
    int y = 640;
    if (!all) { button(fb, (EpdRect){ AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 110 }, "继续学习", true, ID_START); y += 134; }
    else if (ajw_new_left() > 0) { button(fb, (EpdRect){ AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 110 }, "再学一组新词", true, ID_EXTRA); y += 134; }
    button(fb, (EpdRect){ AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 110 }, "返回", false, ID_HOME);
}

static void render_books(uint8_t* fb) {
    if (!s_book_n) center_note(fb, 330, AJ_ICON_LIBRARY, "TF 卡上没有词书", "放到 words 文件夹，或下载");
    const int sh = shade();
    for (int k = 0; k < BOOKS_PER_PAGE; k++) {
        const int i = s_book_page * BOOKS_PER_PAGE + k;
        if (i >= s_book_n) break;
        EpdRect c = { AJ_MARGIN, CARD_Y + k * 136, AJ_W - 2 * AJ_MARGIN, 120 };
        const bool cur = ajw_is_open() && !strcmp(ajw_file(), s_books[i].file);
        aj_card(fb, c);
        hit(c, ID_BOOK0 + i);
        const int x = c.x + 26, xr = c.x + c.width - sh - 24;
        if (cur) draw_tag(fb, xr - aj_text_w(AJ_PX_TINY, "使用中", true) - 24, c.y + 20, "使用中");
        aj_text_fit_t(fb, x, c.y + 18, xr - 150 - x, AJ_PX_BODY + 4, s_books[i].title, true, AJ_T_INK, 15);
        char sub[96];
        if (s_books[i].total < 0) snprintf(sub, sizeof(sub), "%.63s · 未开始", s_books[i].file);
        else snprintf(sub, sizeof(sub), "已学 %d / %d", s_books[i].seen, s_books[i].total);
        aj_text_fit_t(fb, x, c.y + 70, xr - x, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
    }
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, CARD_Y + BOOKS_PER_PAGE * 136 + 4, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);
    button(fb, (EpdRect){ AJ_MARGIN, AJ_H - 210, AJ_W - 2 * AJ_MARGIN, 104 }, "下载词书", false, ID_STORE);
    const int pages = (s_book_n + BOOKS_PER_PAGE - 1) / BOOKS_PER_PAGE;
    if (pages > 1) aj_dots(fb, AJ_W / 2, AJ_H - 70, pages, s_book_page);
}

static void stepper(uint8_t* fb, int y, const char* label, int value, int id_minus) {
    const int sh = shade();
    EpdRect c = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 124 };
    aj_card(fb, c);
    aj_text_t(fb, c.x + 26, c.y + (c.height - sh - AJ_PX_BODY) / 2 - 4, AJ_PX_BODY, label, true, AJ_T_INK, 15);
    const int bw = 84, xr = c.x + c.width - sh - 20, by = c.y + (c.height - sh - 84) / 2;
    button(fb, (EpdRect){ xr - bw, by, bw, 84 }, "+", false, id_minus + 1);
    char v[12];
    snprintf(v, sizeof(v), "%d", value);
    aj_text_center_t(fb, xr - bw - 66, c.y + (c.height - sh - 48) / 2 - 4, 48, v, true, AJ_T_INK, 15);
    button(fb, (EpdRect){ xr - 2 * bw - 132, by, bw, 84 }, "-", false, id_minus);
}

static void render_settings(uint8_t* fb) {
    int y = CARD_Y + 6;
    y += aj_group_title(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, "每天");
    stepper(fb, y, "新词数", ajw_new_per_day(), ID_NEW_M);
    y += 142;
    stepper(fb, y, "复习上限", ajw_rev_per_day(), ID_REV_M);
    y += 170;
    if (!ajw_is_open()) return;
    y += aj_group_title(fb, AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, "本书");
    char t[96];
    snprintf(t, sizeof(t), "%s · 已学 %d / %d", ajw_title(), ajw_seen_count(), ajw_count());
    aj_text_fit_t(fb, AJ_MARGIN + 4, y + 8, AJ_W - 2 * AJ_MARGIN - 8, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
    y += 60;
    button(fb, (EpdRect){ AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 104 }, s_confirm_reset ? "再点一次，清空本书进度" : "重置本书进度",
           s_confirm_reset, ID_RESET);
    y += 140;
    aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_TINY, ja() ? "SM-2 间隔重复 · 词库 JLPT 词表 + JMdict（CC BY-SA 4.0）" : "SM-2 间隔重复 · 词库 ECDICT（MIT）",
                     false, AJ_T_INK, 15);
}

static EpdRect key_rect(int k) {
    const int kw = (AJ_W - 2 * AJ_MARGIN - 9 * 8) / 10;
    const int row = k < 10 ? 0 : k < 19 ? 1 : 2;
    const int col = k < 10 ? k : k < 19 ? k - 10 : k - 19;
    const int x0 = AJ_MARGIN + (row ? (kw + 8) / 2 : 0);
    return (EpdRect){ x0 + col * (kw + 8), KEY_Y + row * (KEY_H + KEY_GAP), kw, KEY_H };
}

// 假名键：k = 列 * 5 + 行，整盘居中。/ Kana key k = column * 5 + row; the grid is centred.
static EpdRect kana_rect(int k) {
    const int col = k / KANA_ROWS, row = k % KANA_ROWS;
    const int x0 = (AJ_W - (KANA_COLS * JA_KEY_W + (KANA_COLS - 1) * JA_KEY_XGAP)) / 2;
    return (EpdRect){ x0 + col * (JA_KEY_W + JA_KEY_XGAP), JA_KEY_Y + row * (JA_KEY_H + JA_KEY_GAP), JA_KEY_W, JA_KEY_H };
}

static EpdRect input_rect(void) {
    if (ja()) return (EpdRect){ AJ_MARGIN, JA_INPUT_Y, AJ_W - 2 * AJ_MARGIN, JA_INPUT_H };
    return (EpdRect){ AJ_MARGIN, SP_INPUT_Y, AJ_W - 2 * AJ_MARGIN, SP_INPUT_H };
}

static void draw_input(uint8_t* fb) {
    const EpdRect r = input_rect();
    aj_fill(fb, (EpdRect){ r.x, r.y, r.width, r.height }, AJ_WHITE);
    aj_card(fb, r);
    const int sh = shade();
    char t[sizeof(s_typed) + 2];
    snprintf(t, sizeof(t), "%s%s", s_typed, s_sp_state == 0 ? "_" : "");
    const int px = ja() ? 48 : 56;
    aj_text_fit_t(fb, r.x + 24, r.y + (r.height - sh - px) / 2 - 4, r.width - sh - 48, px, t, true, AJ_T_INK, 15);
}

static void render_kana_keys(uint8_t* fb) {
    const int sh = shade();
    for (int k = 0; k < KANA_KEYS; k++) {
        const int c = k_kana[k / KANA_ROWS][k % KANA_ROWS];
        if (!c) continue;
        EpdRect r = kana_rect(k);
        aj_button(fb, r, "", false);
        char ch[4];
        u8_put(ch, kana_out(c));
        aj_text_center_t(fb, r.x + (r.width - sh) / 2, r.y + (r.height - sh - 36) / 2 - 4, 36, ch, false, AJ_T_INK, 15);
        hit(r, ID_KEY0 + k);
    }
    // 功能行：平/片假名切换、浊点、半浊点、小写。/ Function row: script toggle, voiced, semi-voiced, small.
    const int y = JA_KEY_Y + KANA_ROWS * (JA_KEY_H + JA_KEY_GAP), gap = 12, bw = (AJ_W - 2 * AJ_MARGIN - 3 * gap) / 4;
    static const char* const k_fn[4] = { NULL, "゛浊音", "゜半浊", "小写" };
    for (int i = 0; i < 4; i++) {
        EpdRect r = { AJ_MARGIN + i * (bw + gap), y, bw, JA_KEY_H };
        const char* label = i ? k_fn[i] : s_kata ? "ア→あ" : "あ→ア";
        button(fb, r, label, false, ID_KANA_MODE + i);
    }
}

static void render_spell(uint8_t* fb) {
    if (s_sp_idx < 0) {
        center_note(fb, 360, AJ_ICON_TEXTSIZE, "还没有学过的词", "先学几个再来测验");
        return;
    }
    const int sh = shade();
    const bool j = ja();
    EpdRect c = { AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, j ? JA_CARD_H : 300 };
    aj_card(fb, c);
    const int x = c.x + 28, w = c.width - sh - 56;
    char n[32];
    if (j) {
        // 有汉字就把写法也给出来，考读音；纯假名词只看释义。/ Show the kanji spelling (a reading test); kana-only words show the meaning only.
        int y = c.y + 20, lines = 4;
        if (!ajw_all_kana(s_card->word)) {
            jp_font_t jf;
            jp_font_begin(&jf);
            aj_text_fit_t(fb, x, y, w, AJ_PX_H1, s_card->word, true, AJ_T_INK, 15);
            jp_font_end(&jf);
            y += AJ_PX_H1 + 16;
            lines = 2;
        }
        aj_text_wrap_t(fb, x, y, w, AJ_PX_SMALL, 40, s_card->mean, lines, false, AJ_T_INK, 15);
        snprintf(n, sizeof(n), "%d 个假名", ajw_kana_count(s_reading));
    } else {
        aj_text_wrap_t(fb, x, c.y + 24, w, AJ_PX_BODY, 44, s_card->mean, 5, false, AJ_T_INK, 15);
        snprintf(n, sizeof(n), "%d 个字母", (int)strlen(s_card->word));
    }
    aj_text_right_t(fb, c.x + c.width - sh - 24, c.y + c.height - sh - 46, AJ_PX_TINY, n, false, AJ_T_INK, 15);
    draw_input(fb);
    const EpdRect in = input_rect();
    const int my = in.y + in.height + (j ? 10 : 16);
    if (s_sp_state == 1) aj_text_center_t(fb, AJ_W / 2, my, AJ_PX_SMALL, j ? "读对了" : "拼对了", true, AJ_T_INK, 15);
    else if (s_sp_state == 2) {
        char t[160];
        if (j) snprintf(t, sizeof(t), "正确读音：%s", s_reading);
        else snprintf(t, sizeof(t), "正确拼写：%s", s_card->word);
        aj_text_center_t(fb, AJ_W / 2, my, AJ_PX_SMALL, t, true, AJ_T_INK, 15);
    }
    int by;
    if (j) {
        render_kana_keys(fb);
        by = JA_KEY_Y + (KANA_ROWS + 1) * (JA_KEY_H + JA_KEY_GAP) + 4;
    } else {
        for (int k = 0; k < KEYS; k++) {
            EpdRect r = key_rect(k);
            aj_button(fb, r, "", false);
            char ch[2] = { k_keys[k], 0 };
            aj_text_center_t(fb, r.x + (r.width - sh) / 2, r.y + (r.height - sh - 40) / 2 - 4, 40, ch, true, AJ_T_INK, 15);
            hit(r, ID_KEY0 + k);
        }
        by = KEY_Y + 3 * (KEY_H + KEY_GAP) + 6;
    }
    const int gap = 16, bw = (AJ_W - 2 * AJ_MARGIN - 2 * gap) / 3, bh = j ? 96 : 110;
    button(fb, (EpdRect){ AJ_MARGIN, by, bw, bh }, "删除", false, ID_DEL);
    button(fb, (EpdRect){ AJ_MARGIN + bw + gap, by, bw, bh }, "提示", false, ID_HINT);
    button(fb, (EpdRect){ AJ_MARGIN + 2 * (bw + gap), by, bw, bh }, s_sp_state ? "下一个" : "提交", true, ID_SUBMIT);
}

static void render_store(uint8_t* fb) {
    const int sh = shade();
    if (!s_dl_n) {
        EpdRect c = { AJ_MARGIN, CARD_Y, AJ_W - 2 * AJ_MARGIN, 330 };
        aj_card(fb, c);
        aj_text_t(fb, c.x + 28, c.y + 26, AJ_PX_H2, "还没有下载线路", true, AJ_T_INK, 15);
        aj_text_wrap_t(fb, c.x + 28, c.y + 96, c.width - sh - 56, AJ_PX_SMALL, 42,
                       "在传书网页「图书」里上传 .tsv 词书\n或在 words 文件夹放 sources.cfg\n（每行：文件名、书名、网址，用 Tab 分隔）", 5,
                       false, AJ_T_INK, 15);
        return;
    }
    // 分区页签：英语 / 日语。/ Section tabs: English / Japanese.
    const int tw = (AJ_W - 2 * AJ_MARGIN - 16) / 2;
    for (int l = 0; l < LANGS; l++) {
        int cnt = 0;
        for (int i = 0; i < s_dl_n; i++) cnt += s_dl[i].lang == l;
        char t[32];
        snprintf(t, sizeof(t), "%s · %d 本", k_lang_tab[l], cnt);
        button(fb, (EpdRect){ AJ_MARGIN + l * (tw + 16), CARD_Y, tw, 80 }, t, l == s_store_lang, ID_TAB0 + l);
    }
    int y = CARD_Y + 100, shown = 0, k = -1;
    const int pages = (store_count() + STORE_PER_PAGE - 1) / STORE_PER_PAGE;
    if (s_store_page >= pages) s_store_page = 0;
    for (int i = 0; i < s_dl_n; i++) {
        if (s_dl[i].lang != s_store_lang) continue;
        k++;
        if (k / STORE_PER_PAGE != s_store_page) continue;
        EpdRect c = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, 98 };
        y += 108;
        shown++;
        aj_card(fb, c);
        hit(c, ID_DL0 + i);
        const int x = c.x + 24, xr = c.x + c.width - sh - 18;
        EpdRect b = { xr - 150, c.y + (c.height - sh - 72) / 2, 150, 72 };
        const bool cur = s_dl_have[i] && ajw_is_open() && !strcmp(ajw_file(), s_dl[i].file);
        aj_button(fb, b, !s_dl_have[i] ? "下载" : cur ? "使用中" : "使用", !s_dl_have[i]);
        aj_text_fit_t(fb, x, c.y + 12, b.x - 16 - x, AJ_PX_BODY, s_dl[i].title, true, AJ_T_INK, 15);
        char sub[64];
        if (s_dl[i].kb) snprintf(sub, sizeof(sub), "约 %d KB · %s", s_dl[i].kb, k_lang_src[s_dl[i].lang]);
        else snprintf(sub, sizeof(sub), "%s", s_dl[i].file);
        aj_text_fit_t(fb, x, c.y + 54, b.x - 16 - x, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
    }
    if (!shown) aj_text_center_t(fb, AJ_W / 2, y + 20, AJ_PX_SMALL, "这个分区还没有词书", false, AJ_T_INK, 15);
    if (pages > 1) aj_dots(fb, AJ_W / 2, AJ_H - 40, pages, s_store_page);
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, y + 10, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);
}

static void render_download(uint8_t* fb) {
    const dl_t* d = &s_dl[s_sel];
    if (s_view == V_CONNECTING) center_note(fb, AJ_H / 2 - 220, AJ_ICON_WIFI, "正在连接 Wi-Fi", d->title);
    else {
        char sub[32];
        snprintf(sub, sizeof(sub), "线路 %d", s_mirror + 1);
        center_note(fb, AJ_H / 2 - 220, AJ_ICON_LIBRARY, d->title, sub);
        uint64_t total = s_total ? s_total : (uint64_t)d->kb * 1024u;
        int pct = total ? (int)(s_done * 100 / total) : 0;
        if (pct > 100) pct = 100;
        const int y = AJ_H / 2 + 30;
        meter(fb, (EpdRect){ AJ_MARGIN + 40, y, AJ_W - 2 * AJ_MARGIN - 80, 24 }, pct, 100, false);
        char t[64];
        snprintf(t, sizeof(t), "%u KB（%d%%）", (unsigned)(s_done / 1024), pct);
        aj_text_center_t(fb, AJ_W / 2, y + 44, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
        s_drawn_pct = pct;
    }
    button(fb, (EpdRect){ AJ_MARGIN, AJ_H - 190, AJ_W - 2 * AJ_MARGIN, 92 }, s_cancel ? "正在取消…" : "取消", false, ID_MAIN);
}

static void words_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    s_hit_n = 0;
    char right[24] = "";
    const char* title = "背单词";
    switch (s_view) {
        case V_STUDY: title = s_flipped ? "释义" : "单词"; snprintf(right, sizeof(right), "剩 %d", ajw_session_left()); break;
        case V_BOOKS: title = "词书"; snprintf(right, sizeof(right), "%d 本", s_book_n); break;
        case V_SETTINGS: title = "学习设置"; break;
        case V_SPELL: title = ja() ? "读音测验" : "拼写测验"; if (s_sp_n) snprintf(right, sizeof(right), "对 %d / %d", s_sp_ok, s_sp_n); break;
        case V_STORE: case V_NO_WIFI: case V_CONNECTING: case V_DOWNLOAD: title = "下载词书"; break;
        default: break;
    }
    aj_header(fb, title, true, right[0] ? right : NULL);
    switch (s_view) {
        case V_HOME: render_home(fb); break;
        case V_STUDY: render_study(fb); break;
        case V_DONE: render_done(fb); break;
        case V_BOOKS: render_books(fb); break;
        case V_SETTINGS: render_settings(fb); break;
        case V_SPELL: render_spell(fb); break;
        case V_STORE: render_store(fb); break;
        case V_NO_WIFI:
            center_note(fb, AJ_H / 2 - 220, AJ_ICON_WIFI, "还没有连过 Wi-Fi", "先在「传书」里选择网络并输入密码");
            button(fb, (EpdRect){ AJ_MARGIN, AJ_H / 2 + 60, AJ_W - 2 * AJ_MARGIN, 92 }, "去连接 Wi-Fi", true, ID_MAIN);
            break;
        case V_CONNECTING:
        case V_DOWNLOAD: render_download(fb); break;
    }
}

/* ---- 动作 / Actions ---- */

static void next_card(void) {
    const int idx = ajw_session_current();
    if (idx < 0) { s_view = V_DONE; s_cur = -1; return; }
    load_card(idx);
}

static void start_session(bool extra) {
    s_msg[0] = 0;
    s_session_total = ajw_session_start(extra);
    if (!s_session_total) { snprintf(s_msg, sizeof(s_msg), "今天没有要学的词"); s_view = V_HOME; return; }
    s_view = V_STUDY;
    next_card();
}

static void spell_next(void) {
    s_typed[0] = 0;
    s_sp_state = 0;
    s_sp_idx = ajw_pick_learned();
    if (s_sp_idx >= 0 && (!s_card || !ajw_read(s_sp_idx, s_card))) s_sp_idx = -1;
    s_reading[0] = 0;
    if (s_sp_idx >= 0) ajw_reading(s_card, s_reading, sizeof(s_reading));
}

static void select_book(const char* file) {
    if (ajw_open(file)) {
        ajw_set_current_file(file);
        s_msg[0] = 0;
        s_view = V_HOME;
    } else {
        snprintf(s_msg, sizeof(s_msg), "打不开这本词书");
        open_current();
    }
}

static void go_home(void) {
    s_view = V_HOME;
    s_msg[0] = 0;
    s_confirm_reset = false;
}

static app_redraw_t back(app_ctx_t* ctx) {
    switch (s_view) {
        case V_HOME: ctx->request_return = true; return APP_REDRAW_NONE;
        case V_CONNECTING:
        case V_DOWNLOAD: s_cancel = true; return APP_REDRAW_PAGE;
        case V_NO_WIFI: s_view = V_STORE; return APP_REDRAW_PAGE;
        case V_STORE: refresh_books(); s_msg[0] = 0; s_view = V_BOOKS; return APP_REDRAW_PAGE;
        default: go_home(); return APP_REDRAW_PAGE;
    }
}

static app_redraw_t spell_key(app_ctx_t* ctx, int id) {
    if (s_sp_state) return APP_REDRAW_NONE;
    size_t n = strlen(s_typed), at = 0;
    if (id == ID_DEL) {
        if (!n) return APP_REDRAW_NONE;
        u8_last(s_typed, &at);  // 按整个 UTF-8 字删 / Delete a whole UTF-8 character
        s_typed[at] = 0;
    } else if (id == ID_DAKU || id == ID_HANDAKU || id == ID_SMALL) {
        const int c = u8_last(s_typed, &at);
        const int m = c ? kana_modify(c, id) : 0;
        if (!m || m == c) return APP_REDRAW_NONE;
        u8_put(s_typed + at, m);
    } else if (ja() && id >= ID_KEY0 && id < ID_KEY0 + KANA_KEYS) {
        const int c = k_kana[(id - ID_KEY0) / KANA_ROWS][(id - ID_KEY0) % KANA_ROWS];
        if (!c || n + 4 >= sizeof(s_typed)) return APP_REDRAW_NONE;
        u8_put(s_typed + n, kana_out(c));
    } else if (!ja() && n + 1 < sizeof(s_typed)) {
        s_typed[n] = k_keys[id - ID_KEY0];
        s_typed[n + 1] = 0;
    } else {
        return APP_REDRAW_NONE;
    }
    // 只局部刷输入框，打字不闪整屏。/ Refresh only the input box so typing does not flash the page.
    draw_input(ctx->fb);
    return APP_REDRAW_AREA;
}

static app_redraw_t words_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const bool busy = s_view == V_CONNECTING || s_view == V_DOWNLOAD;
    if (ev->type == UI_GESTURE_SWIPE_R && !busy) return back(ctx);
    if (s_view == V_BOOKS && (ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_D)) {
        const int pages = (s_book_n + BOOKS_PER_PAGE - 1) / BOOKS_PER_PAGE;
        const int p = s_book_page + (ev->type == UI_GESTURE_SWIPE_U ? 1 : -1);
        if (p < 0 || p >= pages) return APP_REDRAW_NONE;
        s_book_page = p;
        return APP_REDRAW_PAGE;
    }
    if (s_view == V_STORE && (ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_D)) {
        const int pages = (store_count() + STORE_PER_PAGE - 1) / STORE_PER_PAGE;
        const int p = s_store_page + (ev->type == UI_GESTURE_SWIPE_U ? 1 : -1);
        if (p < 0 || p >= pages) return APP_REDRAW_NONE;
        s_store_page = p;
        return APP_REDRAW_PAGE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) return back(ctx);
    const int id = hit_at(ev->x0, ev->y0);
    if (id == ID_NONE || hit_at(ev->x, ev->y) != id) return APP_REDRAW_NONE;
    if (id != ID_RESET) s_confirm_reset = false;
    switch (id) {
        case ID_BOOK: refresh_books(); s_msg[0] = 0; s_view = V_BOOKS; return APP_REDRAW_PAGE;
        case ID_START: start_session(ajw_plan_count() == 0); return APP_REDRAW_PAGE;
        case ID_EXTRA: start_session(true); return APP_REDRAW_PAGE;
        case ID_HOME: go_home(); return APP_REDRAW_PAGE;
        case ID_SPELL: s_view = V_SPELL; s_sp_ok = s_sp_n = 0; spell_next(); return APP_REDRAW_PAGE;
        case ID_SETTINGS: s_view = V_SETTINGS; return APP_REDRAW_PAGE;
        case ID_STORE: s_msg[0] = 0; refresh_have(); s_store_lang = ja() ? LANG_JA : LANG_EN; s_store_page = 0; s_view = V_STORE; return APP_REDRAW_PAGE;
        case ID_TAB0: case ID_TAB0 + 1:
            if (s_store_lang == id - ID_TAB0) return APP_REDRAW_NONE;
            s_store_lang = id - ID_TAB0;
            s_store_page = 0;
            s_msg[0] = 0;
            return APP_REDRAW_PAGE;
        case ID_KANA_MODE:
            if (s_sp_state) return APP_REDRAW_NONE;
            s_kata = !s_kata;
            return APP_REDRAW_PAGE;
        case ID_DAKU: case ID_HANDAKU: case ID_SMALL: return spell_key(ctx, id);
        case ID_FLIP: if (s_flipped) return APP_REDRAW_NONE; s_flipped = true; return APP_REDRAW_PAGE;
        case ID_FORGOT: case ID_UNSURE: case ID_KNOW:
            ajw_session_answer(id == ID_KNOW ? AJW_KNOW : id == ID_UNSURE ? AJW_UNSURE : AJW_FORGOT);
            next_card();
            return APP_REDRAW_PAGE;
        case ID_NEW_M: case ID_NEW_P: ajw_set_new_per_day(ajw_new_per_day() + (id == ID_NEW_P ? 5 : -5)); return APP_REDRAW_PAGE;
        case ID_REV_M: case ID_REV_P: ajw_set_rev_per_day(ajw_rev_per_day() + (id == ID_REV_P ? 20 : -20)); return APP_REDRAW_PAGE;
        case ID_RESET:
            if (!s_confirm_reset) { s_confirm_reset = true; return APP_REDRAW_PAGE; }
            s_confirm_reset = false;
            snprintf(s_msg, sizeof(s_msg), "%s", ajw_reset_progress() ? "已清空本书进度" : "写入 TF 卡失败");
            s_view = V_HOME;
            return APP_REDRAW_PAGE;
        case ID_DEL: return spell_key(ctx, id);
        case ID_HINT:
            if (s_sp_state || s_sp_idx < 0) return APP_REDRAW_NONE;
            if (ja()) {
                // 日语：保留读对的前缀再补一个假名。/ Japanese: keep the correct prefix plus one kana.
                ajw_kana_hint(s_typed, s_reading, s_typed, sizeof(s_typed));
            } else {
                // 保留拼对的前缀，再补一个字母。/ Keep the correct prefix and add one letter.
                size_t k = 0, n = strlen(s_typed), wl = strlen(s_card->word);
                while (k < n && k < wl && (s_typed[k] | 0x20) == (s_card->word[k] | 0x20)) k++;
                if (k < wl && k + 1 < sizeof(s_typed)) { memcpy(s_typed, s_card->word, k + 1); s_typed[k + 1] = 0; }
            }
            draw_input(ctx->fb);
            return APP_REDRAW_AREA;
        case ID_SUBMIT:
            if (s_sp_idx < 0) return APP_REDRAW_NONE;
            if (s_sp_state) { spell_next(); return APP_REDRAW_PAGE; }
            if (!s_typed[0]) return APP_REDRAW_NONE;
            s_sp_n++;
            if (ja() ? ajw_kana_equal(s_typed, s_reading) : ajw_spell_equal(s_typed, s_card->word)) { s_sp_state = 1; s_sp_ok++; }
            else { s_sp_state = 2; ajw_mark_due(s_sp_idx); }
            return APP_REDRAW_PAGE;
        case ID_MAIN:
            if (s_view == V_NO_WIFI) { app_transfer_open_wifi_setup(); ctx->request_app = &app_transfer; return APP_REDRAW_NONE; }
            if (busy && !s_cancel) { s_cancel = true; return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        default: break;
    }
    if (id >= ID_KEY0 && id < ID_KEY0 + (ja() ? KANA_KEYS : KEYS)) return spell_key(ctx, id);
    if (id >= ID_BOOK0 && id < ID_BOOK0 + s_book_n) { select_book(s_books[id - ID_BOOK0].file); return APP_REDRAW_PAGE; }
    if (id >= ID_DL0 && id < ID_DL0 + s_dl_n) {
        const int i = id - ID_DL0;
        if (!s_dl_have[i]) { begin_download(i); return APP_REDRAW_PAGE; }
        select_book(s_dl[i].file);
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

// 实体键：学习中翻面后 左 = 忘了，中 = 认识，右 = 模糊；未翻面时中 = 翻面；主页中 = 开始；书/词库列表左右翻页；其余落到全局。
// 电源键（学习中）：单击 = 翻面 / 认识，双击 = 忘了。
// Hardware keys: studying, once flipped left = forgot, middle = know, right = unsure; unflipped middle = flip; home middle = start;
// book/store lists page with left/right; the rest falls to the global keys. Power key (studying): click = flip / know, double = forgot.
static app_redraw_t answer_word(int a) {
    ajw_session_answer(a);
    next_card();
    return APP_REDRAW_PAGE;
}
static app_redraw_t words_key(app_ctx_t* ctx, int key) {
    if (s_view == V_STUDY) {
        if (!s_flipped) {
            if (key == UI_KEY_2) { s_flipped = true; return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        }
        return key == UI_KEY_1 ? answer_word(AJW_FORGOT) : key == UI_KEY_2 ? answer_word(AJW_KNOW)
             : key == UI_KEY_3 ? answer_word(AJW_UNSURE) : APP_REDRAW_NONE;
    }
    if (s_view == V_HOME && key == UI_KEY_2) { start_session(ajw_plan_count() == 0); return APP_REDRAW_PAGE; }
    if (s_view == V_DONE && key == UI_KEY_2) { go_home(); return APP_REDRAW_PAGE; }
    if ((s_view == V_BOOKS || s_view == V_STORE) && (key == UI_KEY_1 || key == UI_KEY_3)) {
        ui_gesture_event_t ev = { .type = key == UI_KEY_1 ? UI_GESTURE_SWIPE_D : UI_GESTURE_SWIPE_U };
        return words_gesture(ctx, &ev);
    }
    return APP_REDRAW_NONE;
}
static bool words_pwant(void) { return ajie_prefs_pwr_turn() && s_view == V_STUDY; }
static app_redraw_t words_pclick(app_ctx_t* ctx, int dir) {
    (void)ctx;
    if (dir > 0) {
        if (!s_flipped) { s_flipped = true; return APP_REDRAW_PAGE; }
        return answer_word(AJW_KNOW);
    }
    return s_flipped ? answer_word(AJW_FORGOT) : APP_REDRAW_NONE;
}

static EpdRect words_area(app_ctx_t* ctx) {
    (void)ctx;
    return input_rect();
}

static app_redraw_t words_tick(app_ctx_t* ctx) {
    if (s_view == V_CONNECTING) {
        aj_net_state_t n = ajie_session_poll();
        if (n == AJ_NET_FAILED || s_cancel) {
            ajie_session_end();
            s_net = false;
            s_view = V_STORE;
            snprintf(s_msg, sizeof(s_msg), "%s", s_cancel ? "已取消下载" : "Wi-Fi 连接失败，稍后再试");
            s_cancel = false;
            return APP_REDRAW_PAGE;
        }
        if (n != AJ_NET_READY) return APP_REDRAW_NONE;
        // 工作任务等 Wi-Fi 起来再建（Wi-Fi 初始化要内部内存）。/ Create the worker after Wi-Fi is up.
        if (!s_task && xTaskCreatePinnedToCore(worker, "wordsdl", 10240, NULL, 4, &s_task, 1) != pdPASS) {
            s_task = NULL;
            s_view = V_STORE;
            snprintf(s_msg, sizeof(s_msg), "内存不足，无法下载");
            return APP_REDRAW_PAGE;
        }
        s_start = true;
        s_view = V_DOWNLOAD;
        s_drawn_ms = ctx->now_ms;
        return APP_REDRAW_PAGE;
    }
    if (s_view == V_DOWNLOAD) {
        if (s_finished) {
            s_finished = false;
            const esp_err_t err = s_result;
            refresh_have();
            if (err == ESP_OK) snprintf(s_msg, sizeof(s_msg), "已下载「%s」，点一下开始用", s_dl[s_sel].title);
            else if (err == ESP_ERR_INVALID_STATE) snprintf(s_msg, sizeof(s_msg), "已取消下载");
            else if (err == ESP_ERR_NO_MEM) snprintf(s_msg, sizeof(s_msg), "TF 卡空间不足或写入失败");
            else snprintf(s_msg, sizeof(s_msg), "下载失败，换了几条线路都不行");
            s_cancel = false;
            s_view = V_STORE;
            return APP_REDRAW_FULL;
        }
        // 墨水屏刷新慢：进度每变 5% 且隔 1.5 秒才重画。/ Redraw on 5% steps at most every 1.5 s.
        const uint64_t total = s_total ? s_total : (uint64_t)s_dl[s_sel].kb * 1024u;
        const int pct = total ? (int)(s_done * 100 / total) : 0;
        if (pct - s_drawn_pct >= 5 && ctx->now_ms - s_drawn_ms >= 1500 && !(ctx->touch && ctx->touch->touched)) {
            s_drawn_ms = ctx->now_ms;
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    // 首页过了零点就重画（今日计数清零）。/ Redraw home when the date rolls over.
    if (s_view != V_HOME || ctx->now_ms - s_check_ms < 5000 || (ctx->touch && ctx->touch->touched)) return APP_REDRAW_NONE;
    s_check_ms = ctx->now_ms;
    const int d = ajw_today();
    if (d == s_day) return APP_REDRAW_NONE;
    s_day = d;
    return APP_REDRAW_PAGE;
}

/* ---- 生命周期 / Lifecycle ---- */

static void release(void) {
    free(s_card); free(s_books); free(s_dl);
    s_card = NULL; s_books = NULL; s_dl = NULL;
    s_book_n = s_dl_n = 0;
    ajw_close();
}

static void words_enter(app_ctx_t* ctx) {
    ui_menu_handle_set_enabled(false);
    s_view = V_HOME;
    s_msg[0] = 0;
    s_cancel = s_quit = s_finished = s_start = false;
    s_confirm_reset = false;
    s_cur = -1;
    s_kata = false;
    s_card = ps_alloc(sizeof(ajw_card_t));
    s_books = ps_alloc(AJW_MAX_BOOKS * sizeof(ajw_book_info_t));
    s_dl = ps_alloc(DL_MAX * sizeof(dl_t));
    if (s_card) memset(s_card, 0, sizeof(*s_card));
    const int moved = ajw_import_uploads();
    build_sources();
    open_current();
    if (moved > 0) snprintf(s_msg, sizeof(s_msg), "收到 %d 本上传的词书", moved);
    s_day = ajw_today();
    s_check_ms = ctx->now_ms;
}

static void words_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    stop_net();
    release();
}

static void words_media_lost(app_ctx_t* ctx) {
    (void)ctx;
    stop_net();
    ajw_close();
    s_book_n = 0;
    s_view = V_HOME;
    snprintf(s_msg, sizeof(s_msg), "TF 卡不可用");
}

const app_desc_t app_ajie_words = {
    .nav_keys = true,
    .on_key = words_key,
    .wants_power_clicks = words_pwant,
    .on_power_click = words_pclick,
    .title = "背单词 Words",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = words_enter,
    .on_exit = words_exit,
    .on_media_lost = words_media_lost,
    .render = words_render,
    .on_gesture = words_gesture,
    .on_tick = words_tick,
    .area_hint = words_area,
};
