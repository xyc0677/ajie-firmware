/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 背单词引擎实现：词书索引、SM-2 排程、进度文件、每日统计、学习队列。说明见 ajie_words.h。
 * AJie words engine: book index, SM-2 scheduling, progress files, daily stats and the study queue.
 * See ajie_words.h.
 */
#include "ajie_words.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ajie_lunar.h"
#include "ajie_ui.h"
#include "ajie_userdata.h"  // AJie：按用户分进度 / AJie: per-user progress
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"

static const char* TAG = "ajie_words";

#define META_ROOT AJW_DIR "/.ajw"
// AJie 多用户：默认用户的进度仍在 .ajw，其他用户在 .ajw/u<id>。/ AJie users: default in .ajw, others in .ajw/u<id>.
#define META_DIR meta_dir()
#define STATS_PATH stats_path()
#define NS "ajwords"
#define PRG_MAGIC 0x50574A41u  // "AJWP"
#define STATS_MAGIC 0x53574A41u  // "AJWS"
#define SCAN_BUF 4096
#define LINE_BUF 1536
#define QUEUE_CAP 1200
#define Q_IDX 0xFFFFu
#define Q_GRADED (1u << 16)  ///< 本轮已经评过分（再出只为巩固）/ Already graded this session (repeats only drill)
#define Q_NEW (1u << 17)     ///< 进队时是新词 / Was new when queued
#define MATURE_DAYS 21

/* ---- 存储格式 / Storage formats ---- */

// 每词 8 字节。ef = EF×100−100；st 高位 = 学过，低 7 位 = 连续答对次数。
// 8 bytes per word. ef = EF*100-100; st high bit = studied, low 7 bits = repetition count.
typedef struct __attribute__((packed)) {
    uint16_t due;   ///< 到期天序号 / Due day number
    uint16_t ivl;   ///< 间隔天数 / Interval in days
    uint8_t ef;
    uint8_t st;
    uint16_t hash;  ///< 词的哈希，校验词书没变 / Word hash, checks the book did not change
} rec_t;
_Static_assert(sizeof(rec_t) == 8, "rec_t");

typedef struct {
    uint32_t magic;
    uint16_t ver;
    uint16_t rec_size;
    uint32_t count;
    uint32_t seen;
    uint32_t reserved[4];
} prg_head_t;
_Static_assert(sizeof(prg_head_t) == 32, "prg_head_t");

typedef struct {
    uint32_t magic;
    int32_t day;        ///< new_today/rev_today 所属那天 / Day the today counters belong to
    int32_t new_today;
    int32_t rev_today;
    int32_t streak;
    int32_t best;
    int32_t days;
    int32_t last_day;   ///< 最后一次学习那天 / Last study day
} stats_file_t;

typedef struct {
    uint8_t ver;
    uint8_t new_per_day;
    uint16_t rev_per_day;
    char book[AJW_NAME_MAX];
} cfg_t;

static const char* meta_dir(void) {
    static char d[64];
#ifdef ESP_PLATFORM
    extern int ajie_user_current(void);
    const int u = ajie_user_current();
    if (u) { snprintf(d, sizeof(d), META_ROOT "/u%d", u); return d; }
#endif
    snprintf(d, sizeof(d), META_ROOT);
    return d;
}

static const char* stats_path(void) {
    static char p[80];
    snprintf(p, sizeof(p), "%s/stats.bin", meta_dir());
    return p;
}

/* ---- 状态（大块都在 PSRAM）/ State (big blocks in PSRAM) ---- */

static cfg_t s_cfg;
static bool s_cfg_loaded;
static stats_file_t s_st;
static bool s_st_loaded;

static char s_file[AJW_NAME_MAX];
static char s_title[AJW_NAME_MAX];
static int s_n;
static uint32_t* s_off;
static uint16_t* s_hash;
static rec_t* s_rec;
static int s_seen;
static bool s_ja;

static uint32_t* s_q;
static int s_qn, s_qpos, s_qdone;
static int s_last_pick = -1;

static void* ps_alloc(size_t n) {
    void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}

/* ---- 设置 / Settings ---- */

static void cfg_load(void) {
    if (s_cfg_loaded) return;
    s_cfg_loaded = true;
    memset(&s_cfg, 0, sizeof(s_cfg));
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(s_cfg);
        if (nvs_get_blob(h, "cfg", &s_cfg, &n) != ESP_OK || n != sizeof(s_cfg) || s_cfg.ver != 1) memset(&s_cfg, 0, sizeof(s_cfg));
        nvs_close(h);
    }
    s_cfg.book[AJW_NAME_MAX - 1] = 0;
    if (s_cfg.ver != 1) { s_cfg.ver = 1; s_cfg.new_per_day = 20; s_cfg.rev_per_day = 100; }
    if (s_cfg.new_per_day < 5 || s_cfg.new_per_day > 100) s_cfg.new_per_day = 20;
    if (s_cfg.rev_per_day < 20 || s_cfg.rev_per_day > 500) s_cfg.rev_per_day = 100;
}

static void cfg_save(void) {
    nvs_handle_t h;
    if (ajie_user_nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "cfg", &s_cfg, sizeof(s_cfg)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

int ajw_new_per_day(void) { cfg_load(); return s_cfg.new_per_day; }
int ajw_rev_per_day(void) { cfg_load(); return s_cfg.rev_per_day; }
void ajw_set_new_per_day(int n) {
    cfg_load();
    if (n < 5) n = 5;
    if (n > 100) n = 100;
    s_cfg.new_per_day = (uint8_t)n;
    cfg_save();
}
void ajw_set_rev_per_day(int n) {
    cfg_load();
    if (n < 20) n = 20;
    if (n > 500) n = 500;
    s_cfg.rev_per_day = (uint16_t)n;
    cfg_save();
}
const char* ajw_current_file(void) { cfg_load(); return s_cfg.book; }
void ajw_set_current_file(const char* file) {
    cfg_load();
    snprintf(s_cfg.book, sizeof(s_cfg.book), "%s", file ? file : "");
    cfg_save();
}

/* ---- 日期与统计 / Date and stats ---- */

static void stats_load(void) {
    if (s_st_loaded) return;
    s_st_loaded = true;
    memset(&s_st, 0, sizeof(s_st));
    FILE* f = fopen(STATS_PATH, "rb");
    if (f) {
        if (fread(&s_st, 1, sizeof(s_st), f) != sizeof(s_st) || s_st.magic != STATS_MAGIC) memset(&s_st, 0, sizeof(s_st));
        fclose(f);
    }
    s_st.magic = STATS_MAGIC;
}

static void stats_save(void) {
    mkdir(AJW_DIR, 0775);
    mkdir(META_ROOT, 0775);
    mkdir(META_DIR, 0775);
    FILE* f = fopen(STATS_PATH, "wb");
    if (!f) { ESP_LOGW(TAG, "stats write failed"); return; }
    fwrite(&s_st, 1, sizeof(s_st), f);
    fclose(f);
}

static bool clock_today(int* day) {
    int y, m, d, wd, h, mi;
    if (!aj_local_time(&y, &m, &d, &wd, &h, &mi)) return false;
    *day = ajie_days_from_civil(y, m, d);
    return true;
}

int ajw_today(void) {
    int d;
    if (clock_today(&d)) return d;
    stats_load();
    return s_st.last_day > 0 ? s_st.last_day : 0;
}

// 跨天把今日计数清零（只改内存，答题时才写卡）。/ Reset today's counters on a new day (memory only).
static void stats_roll(int today) {
    stats_load();
    if (s_st.day != today) {
        s_st.day = today;
        s_st.new_today = 0;
        s_st.rev_today = 0;
    }
}

void ajw_stats_get(ajw_stats_t* out) {
    const int today = ajw_today();
    stats_roll(today);
    int d;
    out->clock_ok = clock_today(&d);
    out->new_today = s_st.new_today;
    out->rev_today = s_st.rev_today;
    // 昨天也没学，连续就断了。/ The streak is broken when yesterday was skipped too.
    out->streak = s_st.last_day >= today - 1 ? s_st.streak : 0;
    out->best = s_st.best;
    out->days = s_st.days;
}

static void stats_count(bool is_new, int today) {
    stats_roll(today);
    if (s_st.last_day != today) {
        s_st.streak = s_st.last_day == today - 1 ? s_st.streak + 1 : 1;
        s_st.days++;
        s_st.last_day = today;
        if (s_st.streak > s_st.best) s_st.best = s_st.streak;
    }
    if (is_new) s_st.new_today++;
    else s_st.rev_today++;
    stats_save();
}

/* ---- 解析 / Parsing ---- */

static uint16_t word_hash_step(uint32_t* h, unsigned char c) {
    *h = (*h ^ (uint32_t)tolower(c)) * 16777619u;
    return (uint16_t)(*h ^ (*h >> 16));
}

static void copy_field(char* dst, size_t n, const char* src) {
    // 去首尾空白，\n 转换行，\t 转空格。/ Trim; "\n" becomes a newline, "\t" a space.
    while (*src == ' ') src++;
    size_t k = 0;
    for (; *src && k + 1 < n; src++) {
        if (src[0] == '\\' && (src[1] == 'n' || src[1] == 't')) {
            dst[k++] = src[1] == 'n' ? '\n' : ' ';
            src++;
        } else {
            dst[k++] = *src;
        }
    }
    if (*src) {
        // 截断了：退到完整的 UTF-8 字符边界。/ Truncated: back off to a whole UTF-8 character.
        while (k > 0 && ((unsigned char)dst[k - 1] & 0xC0) == 0x80) k--;
        if (k > 0 && ((unsigned char)dst[k - 1] & 0xC0) == 0xC0) k--;
    }
    while (k > 0 && (dst[k - 1] == ' ' || dst[k - 1] == '\n')) k--;
    dst[k] = 0;
}

static int utf8_cp(const unsigned char** p) {
    const unsigned char* s = *p;
    int c = s[0], n = 1;
    if (c >= 0xF0 && s[1] && s[2] && s[3]) { c = ((s[0] & 7) << 18) | ((s[1] & 63) << 12) | ((s[2] & 63) << 6) | (s[3] & 63); n = 4; }
    else if (c >= 0xE0 && s[1] && s[2]) { c = ((s[0] & 15) << 12) | ((s[1] & 63) << 6) | (s[2] & 63); n = 3; }
    else if (c >= 0xC0 && s[1]) { c = ((s[0] & 31) << 6) | (s[1] & 63); n = 2; }
    else if (c >= 0x80) c = -1;
    *p += n;
    return c;
}

void ajw_fold_ipa(const char* in, char* out, size_t n) {
    // 码位 → ASCII。ECDICT 里的 schwa 是西里尔 ә（U+04D9），ɛ 常写成 є（U+0454）。
    // Code point to ASCII. ECDICT writes schwa as Cyrillic U+04D9 and often ɛ as U+0454.
    static const struct { uint16_t cp; char s[4]; } k_map[] = {
        { 0x0251, "a" }, { 0x0250, "a" }, { 0x0252, "o" }, { 0x0254, "o" }, { 0x0259, "e" }, { 0x04D9, "e" },
        { 0x025A, "er" }, { 0x025C, "e" }, { 0x025D, "er" }, { 0x025B, "e" }, { 0x0454, "e" }, { 0x03B5, "e" },
        { 0x00E6, "ae" }, { 0x028C, "^" }, { 0x026A, "i" }, { 0x028A, "u" }, { 0x0283, "sh" }, { 0x0292, "zh" },
        { 0x03B8, "th" }, { 0x00F0, "dh" }, { 0x014B, "ng" }, { 0x0261, "g" }, { 0x02D0, ":" }, { 0x02D1, ":" },
        { 0x02C8, "'" }, { 0x02CC, "," }, { 0x0279, "r" }, { 0x027E, "t" }, { 0x026B, "l" }, { 0x0294, "'" },
        { 0x02A7, "ch" }, { 0x02A4, "dj" }, { 0x0268, "i" }, { 0x0289, "u" }, { 0x0275, "o" }, { 0x0153, "oe" },
        { 0x00F8, "o" }, { 0x2019, "'" }, { 0x2018, "'" }, { 0x00B7, "." },
    };
    size_t k = 0;
    const unsigned char* p = (const unsigned char*)in;
    while (*p && k + 1 < n) {
        const int c = utf8_cp(&p);
        const char* rep = NULL;
        char one[2] = { 0, 0 };
        if (c >= 0x20 && c < 0x7F) { one[0] = (char)c; rep = one; }
        else if (c >= 0xE0 && c <= 0xFF) {
            // 带重音的拉丁元音去掉重音。/ Accented Latin vowels lose their accents.
            static const char k_lat[] = "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
            if (c != 0xE6 && c != 0xF0 && c != 0xF8) { one[0] = k_lat[c - 0xE0]; rep = one; }
        }
        if (!rep)
            for (size_t i = 0; i < sizeof(k_map) / sizeof(k_map[0]); i++)
                if (k_map[i].cp == c) { rep = k_map[i].s; break; }
        // 组合附加符号和其他字符直接丢掉。/ Combining marks and anything else are dropped.
        for (; rep && *rep && k + 1 < n; rep++) out[k++] = *rep;
    }
    out[k] = 0;
}

bool ajw_parse_line(char* line, ajw_card_t* out) {
    memset(out, 0, sizeof(*out));
    if ((unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF) line += 3;
    char* e = line + strcspn(line, "\r\n");
    *e = 0;
    while (*line == ' ') line++;
    if (!*line || *line == '#') return false;
    char* f[4] = { line, NULL, NULL, NULL };
    int nf = 1;
    for (char* p = line; *p && nf < 4; p++)
        if (*p == '\t') { *p = 0; f[nf++] = p + 1; }
    if (nf == 4) { char* t = strchr(f[3], '\t'); if (t) *t = 0; }
    copy_field(out->word, sizeof(out->word), f[0]);
    if (!out->word[0]) return false;
    if (nf == 2) {
        copy_field(out->mean, sizeof(out->mean), f[1]);
        return true;
    }
    if (nf >= 3) {
        char raw[sizeof(out->phon)];
        copy_field(raw, sizeof(raw), f[1]);
        // 去掉音标两边的 / 和 []。/ Strip the slashes or brackets around the phonetic.
        char* r = raw;
        while (*r == '/' || *r == '[') r++;
        size_t l = strlen(r);
        while (l > 0 && (r[l - 1] == '/' || r[l - 1] == ']')) r[--l] = 0;
        // 日语读音（假名）原样保留，不做 IPA 转换。/ Japanese kana readings are kept as is, no IPA fold.
        if (ajw_has_kana(r)) snprintf(out->phon, sizeof(out->phon), "%s", r);
        else ajw_fold_ipa(r, out->phon, sizeof(out->phon));
        copy_field(out->mean, sizeof(out->mean), f[2]);
    }
    if (nf >= 4) copy_field(out->note, sizeof(out->note), f[3]);
    return true;
}

bool ajw_spell_equal(const char* typed, const char* word) {
    while (*typed == ' ') typed++;
    while (*word == ' ') word++;
    size_t a = strlen(typed), b = strlen(word);
    while (a > 0 && typed[a - 1] == ' ') a--;
    while (b > 0 && word[b - 1] == ' ') b--;
    if (a != b) return false;
    for (size_t i = 0; i < a; i++)
        if (tolower((unsigned char)typed[i]) != tolower((unsigned char)word[i])) return false;
    return true;
}

/* ---- 路径 / Paths ---- */

static bool has_ext(const char* name, const char* ext) {
    size_t a = strlen(name), b = strlen(ext);
    return a > b && !strcasecmp(name + a - b, ext);
}

static void stem_of(const char* file, char* out, size_t n) {
    snprintf(out, n, "%s", file);
    char* dot = strrchr(out, '.');
    if (dot && dot != out) *dot = 0;
}

static void prg_path(const char* file, char* out, size_t n) {
    char stem[AJW_NAME_MAX];
    stem_of(file, stem, sizeof(stem));
    snprintf(out, n, "%s/%s.prg", META_DIR, stem);
}

/* ---- 上传搬家与列表 / Upload import and listing ---- */

int ajw_import_uploads(void) {
    DIR* d = opendir(AJW_UPLOAD_DIR);
    if (!d) return 0;
    // 先记下名字再改名，别在遍历时改目录。/ Collect names first; do not rename while iterating.
    char (*names)[AJW_NAME_MAX + 16] = ps_alloc(8 * sizeof(*names));
    int n = 0;
    struct dirent* e;
    while (names && n < 8 && (e = readdir(d)) != NULL)
        if (has_ext(e->d_name, ".words.txt") && strlen(e->d_name) < AJW_NAME_MAX + 10) snprintf(names[n++], sizeof(names[0]), "%.*s", (int)sizeof(names[0]) - 1, e->d_name);
    closedir(d);
    int moved = 0;
    if (n) { mkdir(AJW_DIR, 0775); }
    for (int i = 0; i < n; i++) {
        char from[160], to[160], stem[AJW_NAME_MAX + 16];
        snprintf(stem, sizeof(stem), "%s", names[i]);
        stem[strlen(stem) - strlen(".words.txt")] = 0;
        snprintf(from, sizeof(from), AJW_UPLOAD_DIR "/%s", names[i]);
        snprintf(to, sizeof(to), AJW_DIR "/%.60s.tsv", stem);
        remove(to);  // 同名重传就是更新词书 / A re-upload replaces the book
        if (rename(from, to) == 0) moved++;
        else ESP_LOGW(TAG, "move %s failed: %d", from, errno);
    }
    free(names);
    return moved;
}

static void read_title(const char* file, char* out, size_t n) {
    stem_of(file, out, n);
    char path[160];
    snprintf(path, sizeof(path), AJW_DIR "/%s", file);
    FILE* f = fopen(path, "rb");
    if (!f) return;
    char line[160];
    for (int i = 0; i < 6 && fgets(line, sizeof(line), f); i++) {
        char* p = line;
        if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
        if (p[0] != '#') break;
        if (!strncasecmp(p, "# title:", 8)) {
            p += 8;
            while (*p == ' ') p++;
            p[strcspn(p, "\r\n")] = 0;
            if (*p) snprintf(out, n, "%s", p);
            break;
        }
    }
    fclose(f);
}

static bool read_head(const char* file, prg_head_t* h) {
    char path[160];
    prg_path(file, path, sizeof(path));
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    bool ok = fread(h, 1, sizeof(*h), f) == sizeof(*h) && h->magic == PRG_MAGIC && h->rec_size == sizeof(rec_t);
    fclose(f);
    return ok;
}

int ajw_list_books(ajw_book_info_t* out, int max) {
    DIR* d = opendir(AJW_DIR);
    if (!d) return 0;
    int n = 0;
    struct dirent* e;
    while (n < max && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= AJW_NAME_MAX) continue;
        if (!has_ext(e->d_name, ".tsv") && !has_ext(e->d_name, ".txt")) continue;
        snprintf(out[n].file, sizeof(out[n].file), "%.*s", (int)sizeof(out[n].file) - 1, e->d_name);
        n++;
    }
    closedir(d);
    // 按文件名排序（插入排序，最多几十本）。/ Sort by name (insertion sort; a few dozen at most).
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && strcmp(out[j - 1].file, out[j].file) > 0; j--) {
            ajw_book_info_t t = out[j]; out[j] = out[j - 1]; out[j - 1] = t;
        }
    for (int i = 0; i < n; i++) {
        read_title(out[i].file, out[i].title, sizeof(out[i].title));
        prg_head_t h;
        if (read_head(out[i].file, &h)) { out[i].total = (int)h.count; out[i].seen = (int)h.seen; }
        else { out[i].total = -1; out[i].seen = 0; }
    }
    return n;
}

/* ---- 打开词书 / Opening a book ---- */

void ajw_close(void) {
    free(s_off); free(s_hash); free(s_rec); free(s_q);
    s_off = NULL; s_hash = NULL; s_rec = NULL; s_q = NULL;
    s_n = s_seen = s_qn = s_qpos = s_qdone = 0;
    s_file[0] = s_title[0] = 0;
    s_last_pick = -1;
    s_ja = false;
}

bool ajw_is_open(void) { return s_rec != NULL; }
bool ajw_is_japanese(void) { return s_rec != NULL && s_ja; }
const char* ajw_title(void) { return s_title; }
const char* ajw_file(void) { return s_file; }
int ajw_count(void) { return s_n; }
int ajw_seen_count(void) { return s_seen; }

static bool write_all(void) {
    mkdir(AJW_DIR, 0775);
    mkdir(META_ROOT, 0775);
    mkdir(META_DIR, 0775);
    char path[160];
    prg_path(s_file, path, sizeof(path));
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    prg_head_t h = { .magic = PRG_MAGIC, .ver = 1, .rec_size = sizeof(rec_t), .count = (uint32_t)s_n, .seen = (uint32_t)s_seen };
    bool ok = fwrite(&h, 1, sizeof(h), f) == sizeof(h) && fwrite(s_rec, sizeof(rec_t), (size_t)s_n, f) == (size_t)s_n;
    ok = fclose(f) == 0 && ok;
    return ok;
}

static void write_one(int idx) {
    char path[160];
    prg_path(s_file, path, sizeof(path));
    FILE* f = fopen(path, "r+b");
    if (!f) { write_all(); return; }
    prg_head_t h = { .magic = PRG_MAGIC, .ver = 1, .rec_size = sizeof(rec_t), .count = (uint32_t)s_n, .seen = (uint32_t)s_seen };
    bool ok = fwrite(&h, 1, sizeof(h), f) == sizeof(h);
    ok = ok && fseek(f, (long)(sizeof(h) + (size_t)idx * sizeof(rec_t)), SEEK_SET) == 0;
    ok = ok && fwrite(&s_rec[idx], sizeof(rec_t), 1, f) == 1;
    if (fclose(f) != 0 || !ok) ESP_LOGW(TAG, "progress write failed");
}

// 扫一遍文件：记下每个词行的起点和词哈希，顺便读 "# title:"。
// One pass over the file: record each word line's offset and word hash, and pick up "# title:".
static bool build_index(FILE* f) {
    unsigned char* buf = ps_alloc(SCAN_BUF);
    s_off = ps_alloc(AJW_MAX_WORDS * sizeof(uint32_t));
    s_hash = ps_alloc(AJW_MAX_WORDS * sizeof(uint16_t));
    if (!buf || !s_off || !s_hash) { free(buf); return false; }
    enum { LS, WORD, REST, COMMENT } st = LS;
    char cbuf[96];
    int cl = 0, wl = 0;
    uint32_t h = 0, start = 0, pos = 0;
    uint16_t hv = 0;
    size_t got;
    bool first = true;
#define FINISH_WORD() do { if (wl > 0 && s_n < AJW_MAX_WORDS) { s_off[s_n] = start; s_hash[s_n] = hv; s_n++; } wl = 0; } while (0)
#define FINISH_COMMENT() do { cbuf[cl] = 0; if (!strncasecmp(cbuf, "# title:", 8)) { const char* t = cbuf + 8; while (*t == ' ') t++; \
        if (*t) snprintf(s_title, sizeof(s_title), "%.63s", t); } \
        else if (!strncasecmp(cbuf, "# lang:", 7)) { const char* t = cbuf + 7; while (*t == ' ') t++; \
        if (!strncasecmp(t, "ja", 2)) s_ja = true; } cl = 0; } while (0)
    while ((got = fread(buf, 1, SCAN_BUF, f)) > 0) {
        size_t i = 0;
        if (first) {
            first = false;
            if (got >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF) i = 3;
        }
        for (; i < got; i++) {
            const unsigned char c = buf[i];
            const uint32_t at = pos + (uint32_t)i;
            switch (st) {
                case LS:
                    if (c == '\n' || c == '\r' || c == ' ') break;
                    if (c == '#') { st = COMMENT; cl = 0; cbuf[cl++] = '#'; break; }
                    st = WORD; start = at; h = 2166136261u; wl = 0;
                    /* fall through */
                case WORD:
                    if (c == '\t') { FINISH_WORD(); st = REST; }
                    else if (c == '\n') { FINISH_WORD(); st = LS; }
                    else if (c != '\r') { hv = word_hash_step(&h, c); wl++; }
                    break;
                case REST:
                    if (c == '\n') st = LS;
                    break;
                case COMMENT:
                    if (c == '\n' || c == '\r') { FINISH_COMMENT(); st = c == '\n' ? LS : REST; }
                    else if (cl < (int)sizeof(cbuf) - 1) cbuf[cl++] = (char)c;
                    break;
            }
        }
        pos += (uint32_t)got;
    }
    if (st == WORD) FINISH_WORD();
    if (st == COMMENT) FINISH_COMMENT();
#undef FINISH_WORD
#undef FINISH_COMMENT
    free(buf);
    return s_n > 0;
}

static void load_progress(void) {
    memset(s_rec, 0, (size_t)s_n * sizeof(rec_t));
    char path[160];
    prg_path(s_file, path, sizeof(path));
    FILE* f = fopen(path, "rb");
    bool dirty = true;
    if (f) {
        prg_head_t h;
        if (fread(&h, 1, sizeof(h), f) == sizeof(h) && h.magic == PRG_MAGIC && h.rec_size == sizeof(rec_t)) {
            const int n = (int)h.count < s_n ? (int)h.count : s_n;
            const size_t got = fread(s_rec, sizeof(rec_t), (size_t)n, f);
            dirty = (int)h.count != s_n || got != (size_t)n;
        }
        fclose(f);
    }
    s_seen = 0;
    for (int i = 0; i < s_n; i++) {
        // 词对不上（词书改过）就当新词。/ A mismatched word (edited book) becomes new.
        if (s_rec[i].st && s_rec[i].hash != s_hash[i]) { memset(&s_rec[i], 0, sizeof(rec_t)); dirty = true; }
        if (!s_rec[i].st) s_rec[i].hash = s_hash[i];
        if (s_rec[i].st & 0x80) s_seen++;
    }
    if (dirty) write_all();
}

bool ajw_open(const char* file) {
    ajw_close();
    if (!file || !file[0]) return false;
    char path[160];
    snprintf(path, sizeof(path), AJW_DIR "/%s", file);
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    snprintf(s_file, sizeof(s_file), "%s", file);
    stem_of(file, s_title, sizeof(s_title));
    const bool ok = build_index(f);
    fclose(f);
    if (ok) {
        s_rec = ps_alloc((size_t)s_n * sizeof(rec_t));
        s_q = ps_alloc(QUEUE_CAP * sizeof(uint32_t));
    }
    if (!ok || !s_rec || !s_q) { ajw_close(); return false; }
    load_progress();
    if (!s_ja) {
        // 没写 "# lang:" 时看第一张卡的音标是不是假名。/ Without "# lang:", check whether card 0's phonetic is kana.
        ajw_card_t* c = ps_alloc(sizeof(*c));
        if (c && ajw_read(0, c)) s_ja = ajw_has_kana(c->phon);
        free(c);
    }
    ESP_LOGI(TAG, "opened %s: %d words, %d seen%s", file, s_n, s_seen, s_ja ? ", ja" : "");
    return true;
}

bool ajw_read(int idx, ajw_card_t* out) {
    if (!s_off || idx < 0 || idx >= s_n) return false;
    char path[160];
    snprintf(path, sizeof(path), AJW_DIR "/%s", s_file);
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    char* line = ps_alloc(LINE_BUF);
    bool ok = false;
    if (line && fseek(f, (long)s_off[idx], SEEK_SET) == 0) {
        size_t got = fread(line, 1, LINE_BUF - 1, f);
        line[got] = 0;
        char* nl = strchr(line, '\n');
        if (nl) *nl = 0;
        ok = ajw_parse_line(line, out);
    }
    free(line);
    fclose(f);
    return ok;
}

int ajw_mature_count(void) {
    int n = 0;
    for (int i = 0; i < s_n; i++) n += (s_rec[i].st & 0x80) && s_rec[i].ivl >= MATURE_DAYS;
    return n;
}

int ajw_due_count(void) {
    const int today = ajw_today();
    int n = 0;
    for (int i = 0; i < s_n; i++) n += (s_rec[i].st & 0x80) && s_rec[i].due <= today;
    return n;
}

int ajw_new_left(void) { return s_n - s_seen; }

bool ajw_reset_progress(void) {
    if (!s_rec) return false;
    memset(s_rec, 0, (size_t)s_n * sizeof(rec_t));
    for (int i = 0; i < s_n; i++) s_rec[i].hash = s_hash[i];
    s_seen = 0;
    s_qn = s_qpos = s_qdone = 0;
    return write_all();
}

/* ---- SM-2 ---- */

// 整数版 SM-2：EF×100，最低 130；q<3 从头来（EF 不变）；第一、二次间隔 1 天、6 天，之后 × EF。
// Integer SM-2: EF*100, floor 130; q<3 restarts (EF unchanged); intervals 1, 6, then times EF.
static void sm2(rec_t* r, int q, int today) {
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

/* ---- 队列 / Queue ---- */

int ajw_session_start(bool extra) {
    s_qn = s_qpos = s_qdone = 0;
    if (!s_rec || !s_q) return 0;
    cfg_load();
    const int today = ajw_today();
    stats_roll(today);
    int rev_room = extra ? s_cfg.rev_per_day : s_cfg.rev_per_day - s_st.rev_today;
    int new_room = extra ? s_cfg.new_per_day : s_cfg.new_per_day - s_st.new_today;
    // 先复习，最早到期的先出（按到期日分批扫）。/ Reviews first, most overdue first (scan by due day).
    int min_due = 65535;
    for (int i = 0; i < s_n; i++)
        if ((s_rec[i].st & 0x80) && s_rec[i].due < min_due) min_due = s_rec[i].due;
    for (int d = min_due; d <= today && rev_room > 0 && s_qn < QUEUE_CAP / 2; d++)
        for (int i = 0; i < s_n && rev_room > 0 && s_qn < QUEUE_CAP / 2; i++)
            if ((s_rec[i].st & 0x80) && s_rec[i].due == d) { s_q[s_qn++] = (uint32_t)i; rev_room--; }
    for (int i = 0; i < s_n && new_room > 0 && s_qn < QUEUE_CAP / 2; i++)
        if (!(s_rec[i].st & 0x80)) { s_q[s_qn++] = (uint32_t)i | Q_NEW; new_room--; }
    return s_qn;
}

int ajw_plan_count(void) {
    if (!s_rec) return 0;
    cfg_load();
    stats_roll(ajw_today());
    int rev = s_cfg.rev_per_day - s_st.rev_today, nw = s_cfg.new_per_day - s_st.new_today;
    const int due = ajw_due_count(), left = ajw_new_left();
    rev = rev < 0 ? 0 : rev < due ? rev : due;
    nw = nw < 0 ? 0 : nw < left ? nw : left;
    return rev + nw;
}

int ajw_session_current(void) { return s_q && s_qpos < s_qn ? (int)(s_q[s_qpos] & Q_IDX) : -1; }
bool ajw_session_current_is_new(void) { return s_q && s_qpos < s_qn && (s_q[s_qpos] & Q_NEW) && !(s_q[s_qpos] & Q_GRADED); }
int ajw_session_left(void) { return s_qn - s_qpos; }
int ajw_session_done(void) { return s_qdone; }

void ajw_session_answer(ajw_grade_t g) {
    if (!s_q || s_qpos >= s_qn) return;
    const uint32_t e = s_q[s_qpos];
    const int idx = (int)(e & Q_IDX);
    if (!(e & Q_GRADED)) {
        const int today = ajw_today();
        const bool was_seen = s_rec[idx].st & 0x80;
        sm2(&s_rec[idx], g == AJW_KNOW ? 4 : g == AJW_UNSURE ? 3 : 1, today);
        if (!was_seen) s_seen++;
        write_one(idx);
        stats_count(!was_seen, today);
        s_qdone++;
    }
    s_qpos++;
    // SM-2：q<4 当场再出，隔几张再来。/ SM-2: below q4 comes back a few cards later.
    if (g != AJW_KNOW && s_qn < QUEUE_CAP) {
        int at = s_qpos + 3;
        if (at > s_qn) at = s_qn;
        memmove(&s_q[at + 1], &s_q[at], (size_t)(s_qn - at) * sizeof(uint32_t));
        s_q[at] = e | Q_GRADED;
        s_qn++;
    }
}

/* ---- 拼写 / Spelling ---- */

int ajw_pick_learned(void) {
    if (!s_rec || !s_seen) return -1;
    for (int tries = 0; tries < 4; tries++) {
        int k = (int)(esp_random() % (uint32_t)s_seen);
        for (int i = 0; i < s_n; i++) {
            if (!(s_rec[i].st & 0x80)) continue;
            if (k-- == 0) {
                if (i != s_last_pick || s_seen == 1) { s_last_pick = i; return i; }
                break;
            }
        }
    }
    return s_last_pick;
}

void ajw_mark_due(int idx) {
    if (!s_rec || idx < 0 || idx >= s_n || !(s_rec[idx].st & 0x80)) return;
    s_rec[idx].due = (uint16_t)ajw_today();
    s_rec[idx].ivl = 1;
    s_rec[idx].st = 0x80;
    write_one(idx);
}

/* ---- 日语 / Japanese ---- */

static bool is_kana_cp(int c) { return (c >= 0x3041 && c <= 0x309F) || (c >= 0x30A0 && c <= 0x30FF) || (c >= 0x31F0 && c <= 0x31FF); }

// 比较时跳过的符号：空格、～〜、括号、句点、中点。/ Marks skipped when comparing.
static bool skip_cp(int c) {
    return c == ' ' || c == 0x3000 || c == 0xFF5E || c == 0x301C || c == '(' || c == ')' || c == 0xFF08 || c == 0xFF09 ||
           c == 0x3002 || c == '.' || c == 0x30FB;
}

// 片假名转平假名（ー 等不变）。/ Katakana to hiragana (ー and others unchanged).
static int hira_cp(int c) { return c >= 0x30A1 && c <= 0x30F6 ? c - 0x60 : c; }

static size_t put_utf8(char* out, size_t k, size_t n, int c) {
    unsigned char b[4];
    size_t m;
    if (c < 0x80) { b[0] = (unsigned char)c; m = 1; }
    else if (c < 0x800) { b[0] = (unsigned char)(0xC0 | (c >> 6)); b[1] = (unsigned char)(0x80 | (c & 63)); m = 2; }
    else { b[0] = (unsigned char)(0xE0 | (c >> 12)); b[1] = (unsigned char)(0x80 | ((c >> 6) & 63)); b[2] = (unsigned char)(0x80 | (c & 63)); m = 3; }
    if (k + m >= n) return k;
    memcpy(out + k, b, m);
    return k + m;
}

bool ajw_has_kana(const char* s) {
    const unsigned char* p = (const unsigned char*)s;
    while (*p)
        if (is_kana_cp(utf8_cp(&p))) return true;
    return false;
}

bool ajw_all_kana(const char* s) {
    const unsigned char* p = (const unsigned char*)s;
    bool any = false;
    while (*p) {
        const int c = utf8_cp(&p);
        if (is_kana_cp(c)) any = true;
        else if (!skip_cp(c)) return false;
    }
    return any;
}

void ajw_reading(const ajw_card_t* c, char* out, size_t n) {
    size_t k = strcspn(c->phon, " ");
    if (k == 0 || !ajw_has_kana(c->phon)) { snprintf(out, n, "%s", c->word); return; }
    if (k >= n) k = n - 1;
    memcpy(out, c->phon, k);
    out[k] = 0;
}

const char* ajw_romaji(const ajw_card_t* c) {
    const char* sp = strchr(c->phon, ' ');
    if (!sp || !ajw_has_kana(c->phon)) return "";
    while (*sp == ' ') sp++;
    return sp;
}

// 取下一个参与比较的码位（平假名化），到头返回 0。/ Next compared code point (as hiragana), 0 at the end.
static int next_cmp(const unsigned char** p) {
    while (**p) {
        const int c = utf8_cp(p);
        if (!skip_cp(c)) return hira_cp(c);
    }
    return 0;
}

bool ajw_kana_equal(const char* typed, const char* reading) {
    const unsigned char* a = (const unsigned char*)typed;
    const unsigned char* b = (const unsigned char*)reading;
    for (;;) {
        const int x = next_cmp(&a), y = next_cmp(&b);
        if (x != y) return false;
        if (!x) return true;
    }
}

int ajw_kana_count(const char* reading) {
    const unsigned char* p = (const unsigned char*)reading;
    int n = 0;
    while (next_cmp(&p)) n++;
    return n;
}

void ajw_kana_hint(const char* typed, const char* reading, char* out, size_t n) {
    const unsigned char* a = (const unsigned char*)typed;
    int ok = 0;
    {
        const unsigned char* b = (const unsigned char*)reading;
        for (;;) {
            const int x = next_cmp(&a), y = next_cmp(&b);
            if (!x || !y || x != y) break;
            ok++;
        }
    }
    // 读音的前 ok+1 个假名，用读音原来的写法。/ The reading's first ok+1 kana in their own script.
    const unsigned char* b = (const unsigned char*)reading;
    size_t k = 0;
    for (int i = 0; i <= ok && *b;) {
        const int c = utf8_cp(&b);
        if (skip_cp(c)) continue;
        k = put_utf8(out, k, n, c);
        i++;
    }
    out[k] = 0;
}

void ajw_user_changed(void) {
    // 换用户：设置与统计重新读，下次开词书按新用户的进度。/ New user: reload settings and stats; books reopen with their progress.
    ajw_close();
    s_cfg_loaded = false;
    s_st_loaded = false;
}
