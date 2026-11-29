/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 可变 TTF：卡上按需读扇区，glyf/gvar 能装下就整表进 PSRAM；字形按
 * codepoint/字号/字重缓存。内置字体是 ChillDuanSans 子集。
 * 两个字体槽：系统槽（界面）和阅读槽（正文），各自一份字体实例，同一文件时共享；
 * 卡上字体缺字时从内置字体补。
 *
 * Variable TTF: sector I/O from the card; glyf/gvar map into PSRAM when
 * they fit. Glyphs are cached by codepoint, size and weight. The built-in
 * font is a ChillDuanSans subset.
 * Two font slots: system (UI) and reading (body text), each with its own face,
 * shared when both pick the same file; glyphs missing from a card font come
 * from the built-in one.
 */

#include "ttf_font.h"

#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "settings.h"
#include "ajie_assets.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static void* ttf_malloc(size_t size, void* userdata) {
    (void)userdata;
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void ttf_free(void* ptr, void* userdata) {
    (void)userdata;
    heap_caps_free(ptr);
}

#define STBTT_malloc(x, u) ttf_malloc((x), (u))
#define STBTT_free(x, u) ttf_free((x), (u))
#define STBTT_assert(x) do { if (!(x)) ESP_LOGE("ttf", "assert %s", #x); } while (0)
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma GCC diagnostic pop

/* ---- 调参 / Tunables ---- */
// 哈希桶数。/ Hash buckets.
#define TTF_CACHE_BUCKETS 256
// 两档字号的像素高，对齐 ui_kit 正文/标题。/ Small/large px, matches ui_kit body/title.
#define TTF_PIXEL_SMALL 43
#define TTF_PIXEL_LARGE 67
// 打开字体时顺读进 PSRAM 的 glyf 切片上限。/ Max glyf slice mapped into PSRAM at open.
#define TTF_GLYF_ARENA 131072
// 复合字形展开深度。/ Composite glyph walk limit.
#define TTF_TREE_MAX 48
// 简单轮廓点数；变体表多 4 个幻点。/ Simple-glyph points; gvar adds 4 phantom points.
#define TTF_MAX_PTS 512
#define TTF_MAX_VAR_PTS (TTF_MAX_PTS + 4)
// 单字形 gvar 切片缓冲。/ Per-glyph gvar slice buffer.
#define TTF_GVAR_SLICE_MAX 2048
// wght 轴：ChillDuanSans 常用区间，默认最轻。/ wght axis used by ChillDuanSans; default is lightest.
#define TTF_WGHT_MIN 300
#define TTF_WGHT_MAX 800
#define TTF_WGHT_DEF 300
// FatFs 扇区是 4KB；32 槽把最近扇区留在 PSRAM。/ FatFs sector is 4KB; 32 PSRAM slots keep recent sectors.
#define TTF_IO_BLOCK 4096
#define TTF_IO_SLOTS 32
// 预取时合并的连续块上限。/ Max contiguous blocks merged in one prefetch read.
#define TTF_IO_RUN_MAX 8
#define TTF_PREFETCH_MAX 96
#define TTF_GATHER_MAX 96
// glyf+gvar 整表映射的预留与硬顶。/ Reserve and hard cap for whole-table glyf+gvar maps.
#define TTF_MAP_RESERVE (2560u * 1024u)
#define TTF_MAP_MAX (5u * 1024u * 1024u)

static const char* TAG = "ttf_font";

static const char* const k_font_dirs[] = {
    "/sdcard/assets/fonts",
    "/sdcard/fonts",
};

typedef struct glyph_entry {
    uint32_t codepoint;
    uint8_t size;
    bool missing;  // 本字体没有这个字（gid 0）/ Not in this font (gid 0)
    uint16_t weight;
    uint8_t bold;  // AJie：光栅化时的加粗 px×100（缓存键之一）/ AJie: embolden px x100 at raster time (part of the key)
    int16_t width;
    int16_t height;
    int16_t left;
    int16_t top;
    int16_t advance_x;
    uint8_t* bitmap;
    size_t bitmap_bytes;
    struct glyph_entry* hash_next;
    struct glyph_entry* lru_prev;
    struct glyph_entry* lru_next;
} glyph_entry_t;

typedef struct {
    float scale;
    int ascent;
} ttf_size_metrics_t;

typedef struct {
    char tag[4];
    uint32_t offset;
    uint32_t length;
} sfnt_table_t;

/* ---- SD 分块 IO / SD block I/O ---- */
// 字形/gvar 仍按需从文件取。FatFs 扇区是 4KB，但每个新字往往落在不同扇区，
// 1-bit SD 上一次随机读就要好几毫秒。这里用 32 个 4KB 槽把最近扇区留在
// PSRAM；画一行字之前按文件偏移把用到的块排序合并再读。glyf/gvar 若装得
// 下，打开字体时顺读进 PSRAM，之后冷启动不再碰卡。
// Glyphs/gvar are still fetched on demand. FatFs sectors are 4KB, but each
// new glyph usually sits on a different sector; a random 1-bit SD read costs
// several milliseconds. 32×4KB PSRAM slots keep recent sectors. Before a
// line is drawn, needed blocks are sorted and merged. If glyf/gvar fit,
// they are streamed into PSRAM at open so a cold start does not touch the card.
// AJie：内置字体不再编进程序，开机从 assets 分区只读映射（ajie_assets，走 flash cache，不占 PSRAM/内部 RAM）；
// 映射后的指针和原来 EMBED 时一样当内存字体用。重写分区期间 ajie_assets_readable() 为假，读当失败（缺字）。
// AJie: the built-in font is no longer compiled in; at boot it is mapped read-only from the assets partition
// (ajie_assets, through the flash cache, no PSRAM/internal RAM) and the pointer is used as a memory font exactly
// like the old EMBED blob. While the partition is rewritten ajie_assets_readable() is false and reads fail (missing glyph).

typedef struct {
    uint8_t slice[TTF_GVAR_SLICE_MAX];
    int16_t x[TTF_MAX_PTS];
    int16_t y[TTF_MAX_PTS];
    int16_t endpts[64];
    uint8_t on[TTF_MAX_PTS];
    uint8_t flags[TTF_MAX_PTS];
    float dx[TTF_MAX_PTS];
    float dy[TTF_MAX_PTS];
    float tdx[TTF_MAX_PTS];
    float tdy[TTF_MAX_PTS];
    uint8_t setx[TTF_MAX_PTS];
    uint8_t sety[TTF_MAX_PTS];
    int16_t xdel[TTF_MAX_VAR_PTS];
    int16_t ydel[TTF_MAX_VAR_PTS];
    uint16_t pts[TTF_MAX_VAR_PTS];
    uint16_t shared_pts[TTF_MAX_VAR_PTS];
} ttf_work_t;

/* ---- 字体实例 / Font face ----
 * 一个 face 是一份打开的字体：数据源、工作字体、IO 槽和字形缓存。系统槽和阅读槽各指向一个
 * face（选同一个文件时指向同一个）；另有一个只装内置字体的兜底 face，给卡上字体补缺字。
 * 每个 face 一把递归锁；引擎内部经任务本地的 F 访问当前 face，所以不同任务可同时用不同 face。
 * 结构体放 PSRAM，不占内部 RAM。
 *
 * A face is one opened font: source, working font, I/O slots and glyph cache. The system and
 * reading slots each point at a face (the same one when they pick the same file); a third face
 * holds only the built-in font and fills glyphs missing from card fonts. Each face has a
 * recursive lock; the engine reaches the current face through the task-local F, so different
 * tasks can use different faces at once. Structs live in PSRAM, not internal RAM.
 */
typedef struct ttf_face {
    SemaphoreHandle_t lock;
    size_t cache_limit;   // 字形 LRU 上限 / Glyph LRU cap
    uint32_t map_max;     // glyf/gvar 整表映射上限 / Whole-table map cap
    int base_weight;      // 打开后的默认字重 / Default weight after open
    bool fb_failed;       // 兜底字体打不开，别每个字都重试 / Fallback failed to open; do not retry per glyph
    int font_fd;
    const uint8_t* font_mem;
    uint32_t font_mem_len;
    uint32_t font_file_pos;
    char font_path[TTF_FONT_PATH_MAX];
    int packed_root;
    int packed_weight;
    uint32_t file_glyf_off;
    uint32_t file_glyf_len;
    uint8_t* file_loca;
    uint32_t file_loca_len;
    bool loca_long;
    int num_glyphs;
    uint8_t* glyf_ram;
    bool map_borrowed;  ///< glyf/gvar 直接指向 flash 映射，不归本实例释放 / Points into the flash mapping; not freed here
    uint32_t glyf_ram_off;
    uint32_t glyf_ram_len;
    uint8_t* gvar_ram;
    uint32_t gvar_ram_off;
    uint32_t gvar_ram_len;
    uint8_t* io_data;
    uint8_t* io_run_buf;
    uint32_t io_base[TTF_IO_SLOTS];
    uint16_t io_fill[TTF_IO_SLOTS];
    uint16_t io_age[TTF_IO_SLOTS];
    uint16_t io_clock;
    uint32_t touch_blocks[TTF_PREFETCH_MAX];
    int touch_n;
    uint8_t* font_data;
    uint32_t work_loca_off;
    uint32_t work_glyf_off;
    stbtt_fontinfo font_info;
    bool font_ready;
    ttf_size_metrics_t size_metrics[2];
    int raw_ascent_units;
    int current_weight;
    int wght_min;
    int wght_def;
    int wght_max;
    uint32_t file_gvar_off;
    uint32_t file_gvar_len;
    uint32_t gvar_data_array_off;
    uint32_t* gvar_glyph_off;
    int16_t shared_tuple_f2dot14[8];
    int shared_tuple_count;
    int gvar_axis_count;
    bool gvar_ready;
    ttf_work_t* work;
    struct glyph_entry* cache_buckets[TTF_CACHE_BUCKETS];
    struct glyph_entry* lru_head;
    struct glyph_entry* lru_tail;
    size_t cache_bytes;
} ttf_face_t;

// 本任务正在用的 face；只在持有该 face 锁时非空。/ The face this task is using; set only while holding its lock.
static __thread ttf_face_t* F;

static bool bench_on;
static ttf_bench_stats_t bench;
static int64_t bench_start_us;

// 缺字兜底的一次取字请求。/ One fallback glyph request.
typedef struct {
    uint8_t* fb;        // NULL = 只量 / measure only
    int x, y;
    uint8_t fg;
    const uint8_t* shade;  // AJie：覆盖率→像素值表，NULL = 二值 / AJie: coverage-to-pixel table, NULL = binary
    uint8_t thr;           // 二值阈值 / Binary threshold
    bool advance_only;  // 只要步进，不光栅化 / Advance only, no raster
    int adv, top, below;
} fb_job_t;
static uint32_t s_draw_total, s_draw_miss;  // 缺字统计 / Missing-glyph statistics
static bool can_fallback(uint32_t cp);
static bool fallback_glyph(uint32_t cp, int pixel_height, fb_job_t* job);
/* ---- 字节序与文件读 / Endian and file I/O ---- */
static uint16_t be16(const uint8_t* p) {
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
        | ((uint32_t)p[2] << 8) | p[3];
}

static void put_be16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put_be32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static bool io_read_raw(uint32_t offset, void* dst, size_t n) {
    if (F->font_mem != NULL) {
        if ((uint64_t)offset + n > F->font_mem_len || !ajie_assets_readable()) return false;
        memcpy(dst, F->font_mem + offset, n);
        return true;
    }
    if (F->font_fd < 0) return false;
    int64_t t0 = bench_on ? esp_timer_get_time() : 0;
    bool ok = false;
    do {
        if (F->font_file_pos != offset) {
            if (lseek(F->font_fd, (off_t)offset, SEEK_SET) < 0) {
                F->font_file_pos = UINT32_MAX;
                break;
            }
            F->font_file_pos = offset;
        }
        uint8_t* out = dst;
        size_t done = 0;
        while (done < n) {
            size_t chunk = n - done;
            if (chunk > 16384) chunk = 16384;
            ssize_t got = read(F->font_fd, out + done, chunk);
            if (got <= 0) {
                F->font_file_pos = UINT32_MAX;
                break;
            }
            done += (size_t)got;
            F->font_file_pos = offset + (uint32_t)done;
        }
        ok = done == n;
    } while (0);
    if (bench_on) bench.read_us += esp_timer_get_time() - t0;
    return ok;
}

static void io_reset(void) {
    for (int i = 0; i < TTF_IO_SLOTS; i++) {
        F->io_base[i] = UINT32_MAX;
        F->io_fill[i] = 0;
        F->io_age[i] = 0;
    }
    F->io_clock = 0;
    F->touch_n = 0;
}

static void io_unmap(void) {
    if (F->map_borrowed) {
        // 内置字体的表直接指向资源分区映射，只清指针。/ The built-in font's tables point into the assets mapping; just drop them.
        F->glyf_ram = NULL;
        F->gvar_ram = NULL;
        F->map_borrowed = false;
    }
    heap_caps_free(F->glyf_ram);
    F->glyf_ram = NULL;
    F->glyf_ram_off = 0;
    F->glyf_ram_len = 0;
    heap_caps_free(F->gvar_ram);
    F->gvar_ram = NULL;
    F->gvar_ram_off = 0;
    F->gvar_ram_len = 0;
}

static bool io_ensure(void) {
    if (F->io_data == NULL) {
        F->io_data = heap_caps_malloc(
            (size_t)TTF_IO_SLOTS * TTF_IO_BLOCK,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
        );
        if (F->io_data == NULL) return false;
        io_reset();
    }
    if (F->io_run_buf == NULL) {
        F->io_run_buf = heap_caps_malloc(
            (size_t)TTF_IO_RUN_MAX * TTF_IO_BLOCK,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
        );
    }
    return true;
}

static bool io_from_map(uint32_t off, size_t n, void* dst) {
    // 借用的 flash 映射在资源分区重写期间不可读，当缺字处理。/ A borrowed flash map is unreadable while assets are rewritten.
    if (F->map_borrowed && !ajie_assets_readable()) return false;
    if (F->glyf_ram != NULL && off >= F->glyf_ram_off
        && off + n <= F->glyf_ram_off + F->glyf_ram_len) {
        memcpy(dst, F->glyf_ram + (off - F->glyf_ram_off), n);
        return true;
    }
    if (F->gvar_ram != NULL && off >= F->gvar_ram_off
        && off + n <= F->gvar_ram_off + F->gvar_ram_len) {
        memcpy(dst, F->gvar_ram + (off - F->gvar_ram_off), n);
        return true;
    }
    return false;
}

static bool io_mapped_covers(uint32_t off, uint32_t len) {
    if (len == 0) return true;
    if (F->glyf_ram != NULL && off >= F->glyf_ram_off
        && off + len <= F->glyf_ram_off + F->glyf_ram_len) {
        return true;
    }
    if (F->gvar_ram != NULL && off >= F->gvar_ram_off
        && off + len <= F->gvar_ram_off + F->gvar_ram_len) {
        return true;
    }
    return false;
}

static int io_find(uint32_t base) {
    for (int i = 0; i < TTF_IO_SLOTS; i++) {
        if (F->io_base[i] == base) {
            F->io_age[i] = ++F->io_clock;
            return i;
        }
    }
    return -1;
}

static int io_victim(void) {
    int empty = -1;
    int best = 0;
    for (int i = 0; i < TTF_IO_SLOTS; i++) {
        if (F->io_base[i] == UINT32_MAX) {
            empty = i;
            break;
        }
        if (F->io_age[i] < F->io_age[best]) best = i;
    }
    return empty >= 0 ? empty : best;
}

static bool io_load_block(uint32_t base) {
    if (io_find(base) >= 0) return true;
    if (F->io_data == NULL && !io_ensure()) return false;
    int slot = io_victim();
    uint8_t* dst = F->io_data + (size_t)slot * TTF_IO_BLOCK;
    int64_t t0 = bench_on ? esp_timer_get_time() : 0;
    if (lseek(F->font_fd, (off_t)base, SEEK_SET) < 0) {
        F->font_file_pos = UINT32_MAX;
        if (bench_on) bench.read_us += esp_timer_get_time() - t0;
        return false;
    }
    ssize_t got = read(F->font_fd, dst, TTF_IO_BLOCK);
    if (bench_on) bench.read_us += esp_timer_get_time() - t0;
    if (got <= 0) {
        F->font_file_pos = UINT32_MAX;
        return false;
    }
    F->font_file_pos = base + (uint32_t)got;
    F->io_base[slot] = base;
    F->io_fill[slot] = (uint16_t)got;
    F->io_age[slot] = ++F->io_clock;
    return true;
}

static bool file_read_at(uint32_t offset, void* dst, size_t n) {
    if (n == 0) return true;
    if (F->font_mem != NULL) {
        if (io_from_map(offset, n, dst)) return true;
        return io_read_raw(offset, dst, n);
    }
    if (F->font_fd < 0) return false;
    if (io_from_map(offset, n, dst)) return true;
    if (F->io_data == NULL && !io_ensure()) return io_read_raw(offset, dst, n);

    uint8_t* out = dst;
    uint32_t pos = offset;
    size_t left = n;
    while (left > 0) {
        uint32_t base = pos & ~(uint32_t)(TTF_IO_BLOCK - 1);
        uint32_t skip = pos - base;
        if (!io_load_block(base)) return false;
        int slot = io_find(base);
        if (slot < 0 || skip >= F->io_fill[slot]) return false;
        size_t take = (size_t)F->io_fill[slot] - skip;
        if (take > left) take = left;
        memcpy(out, F->io_data + (size_t)slot * TTF_IO_BLOCK + skip, take);
        out += take;
        pos += (uint32_t)take;
        left -= take;
    }
    return true;
}

static void io_touch(uint32_t off, uint32_t len) {
    if (len == 0 || io_mapped_covers(off, len)) return;
    uint32_t a = off & ~(uint32_t)(TTF_IO_BLOCK - 1);
    uint32_t end = off + len;
    while (a < end && F->touch_n < TTF_PREFETCH_MAX) {
        F->touch_blocks[F->touch_n++] = a;
        a += TTF_IO_BLOCK;
    }
}

static int u32_cmp(const void* a, const void* b) {
    uint32_t x = *(const uint32_t*)a;
    uint32_t y = *(const uint32_t*)b;
    if (x < y) return -1;
    if (x > y) return 1;
    return 0;
}

static bool io_load_run(uint32_t base, int blocks) {
    if (blocks <= 1) return io_load_block(base);
    if (blocks > TTF_IO_RUN_MAX) blocks = TTF_IO_RUN_MAX;
    if (F->io_run_buf == NULL
        || !io_read_raw(base, F->io_run_buf, (size_t)blocks * TTF_IO_BLOCK)) {
        bool ok = true;
        for (int i = 0; i < blocks; i++) {
            if (!io_load_block(base + (uint32_t)i * TTF_IO_BLOCK)) ok = false;
        }
        return ok;
    }
    for (int i = 0; i < blocks; i++) {
        uint32_t b = base + (uint32_t)i * TTF_IO_BLOCK;
        if (io_find(b) >= 0) continue;
        int slot = io_victim();
        memcpy(
            F->io_data + (size_t)slot * TTF_IO_BLOCK,
            F->io_run_buf + (size_t)i * TTF_IO_BLOCK,
            TTF_IO_BLOCK
        );
        F->io_base[slot] = b;
        F->io_fill[slot] = TTF_IO_BLOCK;
        F->io_age[slot] = ++F->io_clock;
    }
    return true;
}

static void io_flush_touches(void) {
    if (F->touch_n <= 0) return;
    if (F->io_data == NULL && !io_ensure()) {
        F->touch_n = 0;
        return;
    }
    qsort(F->touch_blocks, (size_t)F->touch_n, sizeof(F->touch_blocks[0]), u32_cmp);
    int w = 1;
    for (int i = 1; i < F->touch_n; i++) {
        if (F->touch_blocks[i] != F->touch_blocks[w - 1]) {
            F->touch_blocks[w++] = F->touch_blocks[i];
        }
    }
    int i = 0;
    while (i < w) {
        int j = i + 1;
        while (j < w && j - i < TTF_IO_RUN_MAX
               && F->touch_blocks[j] == F->touch_blocks[j - 1] + TTF_IO_BLOCK) {
            j++;
        }
        io_load_run(F->touch_blocks[i], j - i);
        i = j;
    }
    F->touch_n = 0;
}

static bool try_map_table(
    uint32_t off, uint32_t len, uint8_t** ram, uint32_t* ram_off,
    uint32_t* ram_len, const char* name
) {
    if (*ram != NULL || len < 4096) return false;
    // 内置字体在资源分区里已经是只读映射（走 flash cache），直接用，不再拷进 PSRAM。
    // The built-in font is already a read-only mapping of the assets partition (via the flash cache); use it in place.
    if (F->font_mem != NULL && (uint64_t)off + len <= F->font_mem_len) {
        *ram = (uint8_t*)F->font_mem + off;
        *ram_off = off;
        *ram_len = len;
        F->map_borrowed = true;
        ESP_LOGI(TAG, "%s %u KB in place (flash map)", name, (unsigned)(len / 1024));
        return true;
    }
    if (len > F->map_max) return false;
    size_t largest = heap_caps_get_largest_free_block(
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
    );
    if (largest < (size_t)len + TTF_MAP_RESERVE) {
        ESP_LOGI(
            TAG, "%s %u KB, skip map (largest %u KB)",
            name, (unsigned)(len / 1024), (unsigned)(largest / 1024)
        );
        return false;
    }
    uint8_t* p = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == NULL) return false;
    int64_t t0 = esp_timer_get_time();
    if (!io_read_raw(off, p, len)) {
        heap_caps_free(p);
        return false;
    }
    *ram = p;
    *ram_off = off;
    *ram_len = len;
    ESP_LOGI(
        TAG, "mapped %s %u KB in %dms",
        name, (unsigned)(len / 1024),
        (int)((esp_timer_get_time() - t0) / 1000)
    );
    return true;
}

static const char* font_basename(const char* path) {
    const char* slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

// Finder 拷到 FAT 会留下 ._xxx.ttf（AppleDouble）和 .DS_Store，不是真字体。
static bool is_junk_name(const char* name) {
    return name[0] == '.' || strncmp(name, "._", 2) == 0;
}

static bool is_ttf_name(const char* name) {
    if (is_junk_name(name)) return false;
    size_t len = strlen(name);
    return len >= 4 && strcasecmp(name + len - 4, ".ttf") == 0;
}

static void font_stem(const char* path, char* out, size_t n) {
    const char* slash = strrchr(path, '/');
    const char* name = slash != NULL ? slash + 1 : path;
    strlcpy(out, name, n);
    size_t len = strlen(out);
    if (len >= 4 && strcasecmp(out + len - 4, ".ttf") == 0) {
        out[len - 4] = '\0';
    }
}

static int font_item_cmp(const void* a, const void* b) {
    return strcasecmp(
        ((const ttf_font_item_t*)a)->name, ((const ttf_font_item_t*)b)->name
    );
}

static bool catalog_has_name(
    const ttf_font_item_t* items, int n, const char* name
) {
    for (int i = 0; i < n; i++) {
        if (strcasecmp(items[i].name, name) == 0) return true;
    }
    return false;
}

// AJie（A10）：5 KB 字体列表第一次扫描时在 PSRAM 申请（原为内部 RAM 静态数组）。
// AJie (A10): the 5 KB font list is allocated in PSRAM on the first scan (was a static in internal RAM).
static ttf_font_item_t* s_catalog;
static int s_catalog_n;

int ttf_font_scan(void) {
    s_catalog_n = 0;
    if (s_catalog == NULL) {
        s_catalog = heap_caps_calloc(TTF_FONT_MAX, sizeof(*s_catalog), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_catalog == NULL) return 0;
    }
    for (size_t d = 0; d < sizeof(k_font_dirs) / sizeof(k_font_dirs[0]); d++) {
        DIR* dir = opendir(k_font_dirs[d]);
        if (dir == NULL) continue;
        struct dirent* ent;
        while ((ent = readdir(dir)) != NULL && s_catalog_n < TTF_FONT_MAX) {
            if (!is_ttf_name(ent->d_name)) continue;
            char name[TTF_FONT_NAME_MAX];
            font_stem(ent->d_name, name, sizeof(name));
            if (name[0] == '\0' || catalog_has_name(s_catalog, s_catalog_n, name)) {
                continue;
            }
            snprintf(
                s_catalog[s_catalog_n].path, sizeof(s_catalog[s_catalog_n].path),
                "%s/%s", k_font_dirs[d], ent->d_name
            );
            strlcpy(s_catalog[s_catalog_n].name, name, sizeof(s_catalog[0].name));
            // 文件大小给字体页判断能否当系统字体。/ File size lets the font page tell whether it fits as the system font.
            struct stat st;
            s_catalog[s_catalog_n].size =
                stat(s_catalog[s_catalog_n].path, &st) == 0 && st.st_size > 0 ? (uint32_t)st.st_size : 0;
            s_catalog_n++;
        }
        closedir(dir);
    }
    if (s_catalog_n > 1) {
        qsort(s_catalog, (size_t)s_catalog_n, sizeof(s_catalog[0]), font_item_cmp);
    }
    return s_catalog_n;
}

int ttf_font_count(void) {
    return s_catalog_n;
}

const ttf_font_item_t* ttf_font_item(int index) {
    if (index < 0 || index >= s_catalog_n) return NULL;
    return &s_catalog[index];
}

static int try_open_path(const char* path) {
    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        strlcpy(F->font_path, path, sizeof(F->font_path));
        ESP_LOGI(TAG, "using %s", path);
    }
    return fd;
}

static int open_font_file(const char* preferred) {
    if (preferred == NULL || ttf_font_path_is_builtin(preferred)
        || is_junk_name(font_basename(preferred))) {
        return -1;
    }
    return try_open_path(preferred);
}

static bool find_sfnt_table(
    const uint8_t* header, size_t header_len, const char* tag,
    uint32_t* offset, uint32_t* length
) {
    if (header_len < 12) return false;
    uint16_t count = be16(header + 4);
    for (uint16_t i = 0; i < count; i++) {
        size_t rec = 12 + (size_t)i * 16;
        if (rec + 16 > header_len) return false;
        if (memcmp(header + rec, tag, 4) == 0) {
            *offset = be32(header + rec + 8);
            *length = be32(header + rec + 12);
            return true;
        }
    }
    return false;
}

static uint32_t file_glyph_off(int gid) {
    if (gid < 0 || gid > F->num_glyphs) return 0;
    if (F->loca_long) return be32(F->file_loca + (size_t)gid * 4);
    return (uint32_t)be16(F->file_loca + (size_t)gid * 2) * 2u;
}

static uint32_t file_glyph_len(int gid) {
    if (gid < 0 || gid >= F->num_glyphs) return 0;
    uint32_t a = file_glyph_off(gid);
    uint32_t b = file_glyph_off(gid + 1);
    return b > a ? b - a : 0;
}

static void set_work_loca(int gid, uint32_t off) {
    uint8_t* loca = F->font_data + F->work_loca_off;
    if (F->loca_long) {
        put_be32(loca + (size_t)gid * 4, off);
    } else {
        put_be16(loca + (size_t)gid * 2, (uint16_t)(off / 2));
    }
}

static bool enqueue_composite_children(
    const uint8_t* blob, uint32_t blob_len, int* tree, int* tree_n
) {
    if (blob_len < 10) return true;
    if ((int16_t)be16(blob) >= 0) return true;

    size_t p = 10;
    while (p + 4 <= blob_len) {
        uint16_t flags = be16(blob + p);
        int gidx = (int)be16(blob + p + 2);
        p += 4;
        if (flags & 1) {
            if (p + 4 > blob_len) break;
            p += 4;
        } else {
            if (p + 2 > blob_len) break;
            p += 2;
        }
        if (flags & (1 << 3)) p += 2;
        else if (flags & (1 << 6)) p += 4;
        else if (flags & (1 << 7)) p += 8;
        if (gidx >= 0 && gidx < F->num_glyphs) {
            bool seen = false;
            for (int i = 0; i < *tree_n; i++) {
                if (tree[i] == gidx) {
                    seen = true;
                    break;
                }
            }
            if (!seen) {
                if (*tree_n >= TTF_TREE_MAX) return false;
                tree[(*tree_n)++] = gidx;
            }
        }
        if ((flags & (1 << 5)) == 0) break;
    }
    return true;
}

/* ---- gvar 变体 / gvar variation ---- */
static int clamp_weight(int wght) {
    if (wght < F->wght_min) return F->wght_min;
    if (wght > F->wght_max) return F->wght_max;
    return wght;
}

static float f2dot14(int16_t v) {
    return (float)v / 16384.0f;
}

static float norm_wght(void) {
    int w = F->current_weight;
    if (w == F->wght_def) return 0.0f;
    if (w < F->wght_def) {
        if (F->wght_def == F->wght_min) return 0.0f;
        return (float)(w - F->wght_def) / (float)(F->wght_def - F->wght_min);
    }
    if (F->wght_max == F->wght_def) return 0.0f;
    return (float)(w - F->wght_def) / (float)(F->wght_max - F->wght_def);
}

static float tuple_scalar(float peak, float start, float end, bool intermediate) {
    float n = norm_wght();
    if (intermediate) {
        if (n < start || n > end) return 0.0f;
        if (n == peak) return 1.0f;
        if (n < peak) {
            if (peak == start) return 1.0f;
            return (n - start) / (peak - start);
        }
        if (peak == end) return 1.0f;
        return (end - n) / (end - peak);
    }
    if (peak == 0.0f) return 1.0f;
    if (n == peak) return 1.0f;
    if (peak > 0.0f && (n < 0.0f || n > peak)) return 0.0f;
    if (peak < 0.0f && (n > 0.0f || n < peak)) return 0.0f;
    return n / peak;
}

static bool read_packed_points(
    const uint8_t** pp, const uint8_t* end, uint16_t* pts, int* n_out
) {
    if (*pp >= end) return false;
    uint8_t b = *(*pp)++;
    if (b == 0) {
        *n_out = -1;
        return true;
    }
    int count = b;
    if (b & 0x80) {
        if (*pp >= end) return false;
        count = ((b & 0x7F) << 8) | *(*pp)++;
    }
    if (count > TTF_MAX_VAR_PTS) return false;
    int n = 0;
    uint16_t last = 0;
    while (n < count) {
        if (*pp >= end) return false;
        uint8_t ctrl = *(*pp)++;
        int words = ctrl & 0x80;
        int run = (ctrl & 0x7F) + 1;
        for (int i = 0; i < run && n < count; i++) {
            uint16_t delta;
            if (words) {
                if (*pp + 2 > end) return false;
                delta = (uint16_t)(((*pp)[0] << 8) | (*pp)[1]);
                *pp += 2;
            } else {
                if (*pp >= end) return false;
                delta = *(*pp)++;
            }
            last = (uint16_t)(last + delta);
            pts[n++] = last;
        }
    }
    *n_out = n;
    return true;
}

static bool read_packed_deltas(
    const uint8_t** pp, const uint8_t* end, int count, int16_t* out
) {
    int n = 0;
    while (n < count) {
        if (*pp >= end) return false;
        uint8_t ctrl = *(*pp)++;
        int run = (ctrl & 0x3F) + 1;
        if (ctrl & 0x80) {
            for (int i = 0; i < run && n < count; i++) out[n++] = 0;
        } else if (ctrl & 0x40) {
            for (int i = 0; i < run && n < count; i++) {
                if (*pp + 2 > end) return false;
                out[n++] = (int16_t)(((*pp)[0] << 8) | (*pp)[1]);
                *pp += 2;
            }
        } else {
            for (int i = 0; i < run && n < count; i++) {
                if (*pp >= end) return false;
                out[n++] = (int8_t)(*(*pp)++);
            }
        }
    }
    return true;
}

// TrueType IUP：按原坐标在两个已赋值点之间插值未赋值点。
static void iup_contour(float* delta, const int16_t* org, int begin, int end) {
    int n = end - begin + 1;
    if (n <= 0) return;
    int first = -1;
    for (int i = 0; i < n; i++) {
        if (!isnan(delta[begin + i])) {
            first = i;
            break;
        }
    }
    if (first < 0) {
        for (int i = 0; i < n; i++) delta[begin + i] = 0.0f;
        return;
    }
    int touched = 0;
    for (int i = 0; i < n; i++) {
        if (!isnan(delta[begin + i])) touched++;
    }
    if (touched == 1) {
        float v = delta[begin + first];
        for (int i = 0; i < n; i++) delta[begin + i] = v;
        return;
    }

    int prev = first;
    for (int step = 1; step <= n; step++) {
        int i = (first + step) % n;
        if (isnan(delta[begin + i]) && step < n) continue;
        int next = i;
        if (step == n) next = first;
        int ia = begin + prev;
        int ib = begin + next;
        int16_t ca = org[ia];
        int16_t cb = org[ib];
        float da = delta[ia];
        float db = delta[ib];
        int j = (prev + 1) % n;
        while (j != next) {
            int ij = begin + j;
            int16_t c = org[ij];
            if (ca == cb) {
                delta[ij] = da;
            } else if ((c <= ca && c <= cb) || (c >= ca && c >= cb)) {
                int16_t da_abs = c >= ca ? (int16_t)(c - ca) : (int16_t)(ca - c);
                int16_t db_abs = c >= cb ? (int16_t)(c - cb) : (int16_t)(cb - c);
                delta[ij] = da_abs <= db_abs ? da : db;
            } else {
                delta[ij] = da + (db - da) * (float)(c - ca) / (float)(cb - ca);
            }
            j = (j + 1) % n;
        }
        prev = next;
        if (step == n) break;
    }
}

static void iup_axis(
    float* delta, const int16_t* org, int n_pts, const int16_t* endpts, int n_contours
) {
    int start = 0;
    for (int c = 0; c < n_contours; c++) {
        int last = endpts[c];
        if (last >= n_pts) last = n_pts - 1;
        if (last >= start) iup_contour(delta, org, start, last);
        start = last + 1;
    }
    for (int i = 0; i < n_pts; i++) {
        if (isnan(delta[i])) delta[i] = 0.0f;
    }
}

static bool decode_simple_xy(
    const uint8_t* blob, uint32_t len,
    int16_t* x, int16_t* y, uint8_t* on, int16_t* endpts,
    int* n_pts, int* n_contours, const uint8_t** ins, uint16_t* ins_len
) {
    if (len < 10) return false;
    int16_t contours = (int16_t)be16(blob);
    if (contours <= 0 || contours > 64) return false;
    if ((uint32_t)(10 + contours * 2 + 2) > len) return false;
    for (int i = 0; i < contours; i++) endpts[i] = (int16_t)be16(blob + 10 + i * 2);
    int n = endpts[contours - 1] + 1;
    if (n <= 0 || n > TTF_MAX_PTS) return false;
    uint16_t ilen = be16(blob + 10 + contours * 2);
    size_t p = (size_t)(12 + contours * 2 + ilen);
    if (p > len) return false;
    *ins = blob + 12 + contours * 2;
    *ins_len = ilen;

    uint8_t* flags = F->work->flags;
    int i = 0;
    while (i < n) {
        if (p >= len) return false;
        uint8_t f = blob[p++];
        flags[i] = f;
        i++;
        if (f & 0x08) {
            if (p >= len) return false;
            int rep = blob[p++];
            while (rep-- > 0 && i < n) flags[i++] = f;
        }
    }
    int16_t acc = 0;
    for (i = 0; i < n; i++) {
        uint8_t f = flags[i];
        if (f & 0x02) {
            if (p >= len) return false;
            int16_t d = blob[p++];
            acc = (int16_t)(acc + ((f & 0x10) ? d : -d));
        } else if (!(f & 0x10)) {
            if (p + 2 > len) return false;
            acc = (int16_t)(acc + (int16_t)be16(blob + p));
            p += 2;
        }
        x[i] = acc;
        on[i] = (uint8_t)(f & 0x01);
    }
    acc = 0;
    for (i = 0; i < n; i++) {
        uint8_t f = flags[i];
        if (f & 0x04) {
            if (p >= len) return false;
            int16_t d = blob[p++];
            acc = (int16_t)(acc + ((f & 0x20) ? d : -d));
        } else if (!(f & 0x20)) {
            if (p + 2 > len) return false;
            acc = (int16_t)(acc + (int16_t)be16(blob + p));
            p += 2;
        }
        y[i] = acc;
    }
    *n_pts = n;
    *n_contours = contours;
    return true;
}

static uint32_t encode_simple_xy(
    uint8_t* out, uint32_t cap,
    const int16_t* x, const int16_t* y, const uint8_t* on,
    const int16_t* endpts, int n_pts, int n_contours,
    const uint8_t* ins, uint16_t ins_len
) {
    uint32_t need = (uint32_t)(10 + n_contours * 2 + 2 + ins_len + n_pts * 5);
    if (need > cap) return 0;
    put_be16(out, (uint16_t)n_contours);
    int16_t xmin = x[0], xmax = x[0], ymin = y[0], ymax = y[0];
    for (int i = 1; i < n_pts; i++) {
        if (x[i] < xmin) xmin = x[i];
        if (x[i] > xmax) xmax = x[i];
        if (y[i] < ymin) ymin = y[i];
        if (y[i] > ymax) ymax = y[i];
    }
    put_be16(out + 2, (uint16_t)xmin);
    put_be16(out + 4, (uint16_t)ymin);
    put_be16(out + 6, (uint16_t)xmax);
    put_be16(out + 8, (uint16_t)ymax);
    for (int i = 0; i < n_contours; i++) {
        put_be16(out + 10 + i * 2, (uint16_t)endpts[i]);
    }
    put_be16(out + 10 + n_contours * 2, ins_len);
    size_t p = (size_t)(12 + n_contours * 2);
    if (ins_len > 0) memcpy(out + p, ins, ins_len);
    p += ins_len;
    for (int i = 0; i < n_pts; i++) out[p++] = (uint8_t)(on[i] ? 0x01 : 0x00);
    int16_t prev = 0;
    for (int i = 0; i < n_pts; i++) {
        int16_t d = (int16_t)(x[i] - prev);
        if (d == 0) {
            out[12 + n_contours * 2 + ins_len + i] |= 0x10;
        } else {
            put_be16(out + p, (uint16_t)d);
            p += 2;
        }
        prev = x[i];
    }
    prev = 0;
    for (int i = 0; i < n_pts; i++) {
        int16_t d = (int16_t)(y[i] - prev);
        if (d == 0) {
            out[12 + n_contours * 2 + ins_len + i] |= 0x20;
        } else {
            put_be16(out + p, (uint16_t)d);
            p += 2;
        }
        prev = y[i];
    }
    return (uint32_t)p;
}

static bool apply_gvar_deltas(
    float* dx, float* dy, const int16_t* ox, const int16_t* oy,
    int n_outline, int n_var, const int16_t* endpts, int n_contours,
    const uint8_t* data, uint32_t data_len
) {
    if (data_len < 4) return false;
    uint16_t tvc = be16(data);
    int tuple_n = tvc & 0x0FFF;
    bool share_pts = (tvc & 0x8000) != 0;
    uint16_t data_off = be16(data + 2);
    if (data_off > data_len) return false;

    const uint8_t* hp = data + 4;
    const uint8_t* end = data + data_len;
    const uint8_t* sp = data + data_off;
    uint16_t* shared_pts = F->work->shared_pts;
    int shared_n = -2;
    if (share_pts) {
        if (!read_packed_points(&sp, end, shared_pts, &shared_n)) return false;
    }

    int16_t* xdel = F->work->xdel;
    int16_t* ydel = F->work->ydel;
    uint16_t* pts = F->work->pts;

    for (int t = 0; t < tuple_n; t++) {
        if (hp + 4 > end) return false;
        uint16_t ti = be16(hp + 2);
        hp += 4;
        float peak = 0.0f, start = 0.0f, endc = 0.0f;
        bool intermediate = (ti & 0x4000) != 0;
        if (ti & 0x8000) {
            if (hp + 2 > end) return false;
            peak = f2dot14((int16_t)be16(hp));
            hp += 2;
        } else {
            int idx = ti & 0x0FFF;
            if (idx >= F->shared_tuple_count) return false;
            peak = f2dot14(F->shared_tuple_f2dot14[idx]);
        }
        if (intermediate) {
            if (hp + 4 > end) return false;
            start = f2dot14((int16_t)be16(hp));
            endc = f2dot14((int16_t)be16(hp + 2));
            hp += 4;
        }
        float scalar = tuple_scalar(peak, start, endc, intermediate);
        int pn = -1;
        if (ti & 0x2000) {
            if (!read_packed_points(&sp, end, pts, &pn)) return false;
        } else if (share_pts) {
            pn = shared_n;
            if (pn > 0) memcpy(pts, shared_pts, (size_t)pn * sizeof(pts[0]));
        }
        int delta_n = (pn < 0) ? n_var : pn;
        if (delta_n > TTF_MAX_VAR_PTS) return false;
        if (!read_packed_deltas(&sp, end, delta_n, xdel)) return false;
        if (!read_packed_deltas(&sp, end, delta_n, ydel)) return false;
        if (scalar == 0.0f) continue;

        float* tdx = F->work->tdx;
        float* tdy = F->work->tdy;
        uint8_t* setx = F->work->setx;
        uint8_t* sety = F->work->sety;
        memset(setx, 0, (size_t)n_outline);
        memset(sety, 0, (size_t)n_outline);
        memset(tdx, 0, sizeof(F->work->tdx));
        memset(tdy, 0, sizeof(F->work->tdy));
        if (pn < 0) {
            for (int i = 0; i < n_outline && i < delta_n; i++) {
                tdx[i] = (float)xdel[i] * scalar;
                tdy[i] = (float)ydel[i] * scalar;
                setx[i] = 1;
                sety[i] = 1;
            }
        } else {
            for (int i = 0; i < pn; i++) {
                int pi = pts[i];
                if (pi < n_outline) {
                    tdx[pi] = (float)xdel[i] * scalar;
                    tdy[pi] = (float)ydel[i] * scalar;
                    setx[pi] = 1;
                    sety[pi] = 1;
                }
            }
            for (int i = 0; i < n_outline; i++) {
                if (!setx[i]) tdx[i] = NAN;
                if (!sety[i]) tdy[i] = NAN;
            }
            iup_axis(tdx, ox, n_outline, endpts, n_contours);
            iup_axis(tdy, oy, n_outline, endpts, n_contours);
        }
        for (int i = 0; i < n_outline; i++) {
            dx[i] += tdx[i];
            dy[i] += tdy[i];
        }
        (void)n_var;
    }
    return true;
}

static bool apply_gvar_simple(uint8_t* blob, uint32_t* len, uint32_t cap, int gid) {
    uint32_t a = F->gvar_glyph_off[gid];
    uint32_t b = F->gvar_glyph_off[gid + 1];
    if (b <= a || b - a > TTF_GVAR_SLICE_MAX) return true;
    uint8_t* slice = F->work->slice;
    if (!file_read_at(F->file_gvar_off + F->gvar_data_array_off + a, slice, b - a)) {
        return false;
    }

    int16_t* x = F->work->x;
    int16_t* y = F->work->y;
    int16_t* endpts = F->work->endpts;
    uint8_t* on = F->work->on;
    int n_pts = 0, n_contours = 0;
    const uint8_t* ins = NULL;
    uint16_t ins_len = 0;
    if (!decode_simple_xy(blob, *len, x, y, on, endpts, &n_pts, &n_contours, &ins, &ins_len)) {
        return true;
    }
    int n_var = n_pts + 4;
    float* dx = F->work->dx;
    float* dy = F->work->dy;
    memset(dx, 0, sizeof(F->work->dx));
    memset(dy, 0, sizeof(F->work->dy));
    if (!apply_gvar_deltas(
            dx, dy, x, y, n_pts, n_var, endpts, n_contours, slice, b - a
        )) {
        return true;
    }
    for (int i = 0; i < n_pts; i++) {
        x[i] = (int16_t)lroundf((float)x[i] + dx[i]);
        y[i] = (int16_t)lroundf((float)y[i] + dy[i]);
    }
    uint32_t encoded = encode_simple_xy(
        blob, cap, x, y, on, endpts, n_pts, n_contours, ins, ins_len
    );
    if (encoded == 0) return false;
    *len = encoded;
    return true;
}

static bool apply_gvar_composite(uint8_t* blob, uint32_t len, int gid) {
    uint32_t a = F->gvar_glyph_off[gid];
    uint32_t b = F->gvar_glyph_off[gid + 1];
    if (b <= a || b - a > TTF_GVAR_SLICE_MAX) return true;
    uint8_t* slice = F->work->slice;
    if (!file_read_at(F->file_gvar_off + F->gvar_data_array_off + a, slice, b - a)) {
        return false;
    }

    typedef struct {
        size_t arg_off;
        bool words;
        int16_t x;
        int16_t y;
    } comp_t;
    comp_t comps[16];
    int ncomp = 0;
    size_t p = 10;
    while (p + 4 <= len && ncomp < 16) {
        uint16_t flags = be16(blob + p);
        p += 4;
        comps[ncomp].arg_off = p;
        comps[ncomp].words = (flags & 1) != 0;
        if (flags & 1) {
            if (p + 4 > len) break;
            comps[ncomp].x = (int16_t)be16(blob + p);
            comps[ncomp].y = (int16_t)be16(blob + p + 2);
            p += 4;
        } else {
            if (p + 2 > len) break;
            comps[ncomp].x = (int8_t)blob[p];
            comps[ncomp].y = (int8_t)blob[p + 1];
            p += 2;
        }
        if (flags & (1 << 3)) p += 2;
        else if (flags & (1 << 6)) p += 4;
        else if (flags & (1 << 7)) p += 8;
        ncomp++;
        if ((flags & (1 << 5)) == 0) break;
    }
    if (ncomp == 0) return true;

    // 复合 gvar 点序：4 个幻影点 + 每分量 4 点，前两个是原点 x/y。
    int n_var = 4 + 4 * ncomp;
    const uint8_t* data = slice;
    uint32_t data_len = b - a;
    if (data_len < 4) return true;
    uint16_t tvc = be16(data);
    int tuple_n = tvc & 0x0FFF;
    bool share_pts = (tvc & 0x8000) != 0;
    uint16_t data_off = be16(data + 2);
    if (data_off > data_len) return true;
    const uint8_t* hp = data + 4;
    const uint8_t* end = data + data_len;
    const uint8_t* sp = data + data_off;
    uint16_t* shared_pts = F->work->shared_pts;
    int shared_n = -2;
    if (share_pts && !read_packed_points(&sp, end, shared_pts, &shared_n)) return true;

    int16_t* xdel = F->work->xdel;
    int16_t* ydel = F->work->ydel;
    uint16_t* pts = F->work->pts;
    float cdx[16] = {0};
    float cdy[16] = {0};

    for (int t = 0; t < tuple_n; t++) {
        if (hp + 4 > end) break;
        uint16_t ti = be16(hp + 2);
        hp += 4;
        float peak = 0.0f, start = 0.0f, endc = 0.0f;
        bool intermediate = (ti & 0x4000) != 0;
        if (ti & 0x8000) {
            if (hp + 2 > end) break;
            peak = f2dot14((int16_t)be16(hp));
            hp += 2;
        } else {
            int idx = ti & 0x0FFF;
            if (idx >= F->shared_tuple_count) break;
            peak = f2dot14(F->shared_tuple_f2dot14[idx]);
        }
        if (intermediate) {
            if (hp + 4 > end) break;
            start = f2dot14((int16_t)be16(hp));
            endc = f2dot14((int16_t)be16(hp + 2));
            hp += 4;
        }
        float scalar = tuple_scalar(peak, start, endc, intermediate);
        int pn = -1;
        if (ti & 0x2000) {
            if (!read_packed_points(&sp, end, pts, &pn)) break;
        } else if (share_pts) {
            pn = shared_n;
            if (pn > 0) memcpy(pts, shared_pts, (size_t)pn * sizeof(pts[0]));
        }
        int delta_n = (pn < 0) ? n_var : pn;
        if (delta_n > TTF_MAX_VAR_PTS) break;
        if (!read_packed_deltas(&sp, end, delta_n, xdel)) break;
        if (!read_packed_deltas(&sp, end, delta_n, ydel)) break;
        if (scalar == 0.0f) continue;

        if (pn < 0) {
            for (int i = 0; i < ncomp; i++) {
                int pi = 4 + 4 * i;
                if (pi < delta_n) cdx[i] += (float)xdel[pi] * scalar;
                if (pi + 1 < delta_n) cdy[i] += (float)ydel[pi] * scalar;
            }
        } else {
            for (int i = 0; i < pn; i++) {
                int pi = pts[i];
                if (pi < 4) continue;
                int ci = (pi - 4) / 4;
                int which = (pi - 4) % 4;
                if (ci < 0 || ci >= ncomp) continue;
                if (which == 0) cdx[ci] += (float)xdel[i] * scalar;
                if (which == 1) cdy[ci] += (float)ydel[i] * scalar;
            }
        }
    }

    for (int i = 0; i < ncomp; i++) {
        int16_t nx = (int16_t)lroundf((float)comps[i].x + cdx[i]);
        int16_t ny = (int16_t)lroundf((float)comps[i].y + cdy[i]);
        uint8_t* arg = blob + comps[i].arg_off;
        if (comps[i].words) {
            put_be16(arg, (uint16_t)nx);
            put_be16(arg + 2, (uint16_t)ny);
        } else {
            if (nx < -128) nx = -128;
            if (nx > 127) nx = 127;
            if (ny < -128) ny = -128;
            if (ny > 127) ny = 127;
            arg[0] = (uint8_t)nx;
            arg[1] = (uint8_t)ny;
        }
    }
    return true;
}

static bool ensure_work(void) {
    if (F->work != NULL) return true;
    F->work = heap_caps_calloc(1, sizeof(ttf_work_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return F->work != NULL;
}

static bool apply_gvar_to_blob(uint8_t* blob, uint32_t* len, uint32_t cap, int gid) {
    if (!F->gvar_ready || F->current_weight == F->wght_def || gid < 0 || gid >= F->num_glyphs) {
        return true;
    }
    if (!ensure_work()) return false;
    if (*len < 2) return true;
    int16_t contours = (int16_t)be16(blob);
    if (contours > 0) return apply_gvar_simple(blob, len, cap, gid);
    if (contours < 0) return apply_gvar_composite(blob, *len, gid);
    return true;
}

static void reset_variation(void) {
    F->gvar_ready = false;
    heap_caps_free(F->gvar_glyph_off);
    F->gvar_glyph_off = NULL;
    F->file_gvar_off = 0;
    F->file_gvar_len = 0;
    F->gvar_data_array_off = 0;
    F->shared_tuple_count = 0;
    F->gvar_axis_count = 0;
    F->wght_min = TTF_WGHT_MIN;
    F->wght_def = TTF_WGHT_DEF;
    F->wght_max = TTF_WGHT_MAX;
    F->current_weight = TTF_WGHT_DEF;
}

static bool load_variation(const uint8_t* header, size_t header_len) {
    reset_variation();
    uint32_t fvar_off = 0, fvar_len = 0;
    uint32_t gvar_off = 0, gvar_len = 0;
    if (!find_sfnt_table(header, header_len, "fvar", &fvar_off, &fvar_len)
        || !find_sfnt_table(header, header_len, "gvar", &gvar_off, &gvar_len)) {
        ESP_LOGW(TAG, "no fvar/gvar, weight locked to default");
        return false;
    }
    F->file_gvar_len = gvar_len;
    uint8_t fvar[32];
    if (!file_read_at(fvar_off, fvar, sizeof(fvar))) return false;
    uint16_t axis_off = be16(fvar + 4);
    uint16_t axis_n = be16(fvar + 8);
    uint16_t axis_sz = be16(fvar + 10);
    if (axis_n < 1 || axis_sz < 20) return false;
    uint8_t axis[20];
    if (!file_read_at(fvar_off + axis_off, axis, 20)) return false;
    if (memcmp(axis, "wght", 4) != 0) {
        ESP_LOGW(TAG, "first axis is not wght");
    }
    F->wght_min = (int)lroundf((float)((int32_t)be32(axis + 4)) / 65536.0f);
    F->wght_def = (int)lroundf((float)((int32_t)be32(axis + 8)) / 65536.0f);
    F->wght_max = (int)lroundf((float)((int32_t)be32(axis + 12)) / 65536.0f);

    uint8_t gh[20];
    if (!file_read_at(gvar_off, gh, sizeof(gh))) return false;
    F->gvar_axis_count = be16(gh + 4);
    F->shared_tuple_count = be16(gh + 6);
    uint32_t shared_off = be32(gh + 8);
    uint16_t gc = be16(gh + 12);
    uint16_t flags = be16(gh + 14);
    F->gvar_data_array_off = be32(gh + 16);
    const bool gvar_long = (flags & 1u) != 0;
    if (gc != (uint16_t)F->num_glyphs || F->gvar_axis_count < 1) {
        ESP_LOGW(TAG, "gvar header mismatch gc=%u flags=%u", gc, flags);
        return false;
    }
    if (F->shared_tuple_count > 8) F->shared_tuple_count = 8;
    if (F->shared_tuple_count > 0) {
        uint8_t st[16];
        if (!file_read_at(gvar_off + shared_off, st, (size_t)F->shared_tuple_count * 2)) {
            return false;
        }
        for (int i = 0; i < F->shared_tuple_count; i++) {
            F->shared_tuple_f2dot14[i] = (int16_t)be16(st + i * 2);
        }
    }
    F->gvar_glyph_off = heap_caps_malloc(
        (size_t)(F->num_glyphs + 1) * 4, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
    );
    if (F->gvar_glyph_off == NULL) return false;
    // 短偏移是 16 位字偏移（×2）；子集 TTF 常走短格式，源 VF 是长格式。
    const size_t off_bytes = (size_t)(F->num_glyphs + 1) * (gvar_long ? 4u : 2u);
    if (!file_read_at(gvar_off + 20, F->gvar_glyph_off, off_bytes)) {
        heap_caps_free(F->gvar_glyph_off);
        F->gvar_glyph_off = NULL;
        return false;
    }
    uint8_t* raw = (uint8_t*)F->gvar_glyph_off;
    if (gvar_long) {
        for (int i = 0; i <= F->num_glyphs; i++) {
            F->gvar_glyph_off[i] = be32(raw + (size_t)i * 4);
        }
    } else {
        for (int i = F->num_glyphs; i >= 0; i--) {
            F->gvar_glyph_off[i] = (uint32_t)be16(raw + (size_t)i * 2) * 2u;
        }
    }
    F->file_gvar_off = gvar_off;
    F->gvar_ready = true;
    F->current_weight = 400;
    ESP_LOGI(
        TAG, "gvar wght %d..%d def %d, %d shared tuples",
        F->wght_min, F->wght_max, F->wght_def, F->shared_tuple_count
    );
    return true;
}

// 把当前字形及其复合引用从 SD 填进工作字体的 glyf 窗口，并改写 loca。
static bool pack_glyph_tree(int root_gid) {
    if (root_gid == F->packed_root && F->current_weight == F->packed_weight) {
        return true;
    }
    if (root_gid < 0 || root_gid >= F->num_glyphs) return true;

    int tree[TTF_TREE_MAX];
    int tree_n = 0;
    tree[tree_n++] = root_gid;

    uint8_t* arena = F->font_data + F->work_glyf_off;
    uint32_t packed = 0;
    for (int i = 0; i < tree_n; i++) {
        int gid = tree[i];
        uint32_t len = file_glyph_len(gid);
        if (packed + len > TTF_GLYF_ARENA) {
            ESP_LOGE(TAG, "glyf arena overflow gid=%d len=%u", gid, (unsigned)len);
            return false;
        }
        uint8_t* blob = arena + packed;
        if (len > 0
            && !file_read_at(F->file_glyf_off + file_glyph_off(gid), blob, len)) {
            return false;
        }
        uint32_t used = len;
        if (len > 0) {
            uint32_t varied = len;
            if (apply_gvar_to_blob(
                    blob, &varied, TTF_GLYF_ARENA - packed, gid
                )) {
                used = varied;
            }
        }
        set_work_loca(gid, packed);
        packed += used;
        packed = (packed + 3u) & ~3u;
        if (packed > TTF_GLYF_ARENA) return false;
        set_work_loca(gid + 1, packed);
        if (used >= 2 && !enqueue_composite_children(blob, used, tree, &tree_n)) {
            return false;
        }
    }
    F->packed_root = root_gid;
    F->packed_weight = F->current_weight;
    return true;
}

static uint32_t align4(uint32_t v) {
    return (v + 3u) & ~3u;
}

static bool copy_table(
    uint8_t* dst, uint32_t dst_off, uint32_t file_off, uint32_t length
) {
    return file_read_at(file_off, dst + dst_off, length);
}

static uint8_t* build_working_font(const uint8_t* header, size_t header_len) {
    const char* tags[] = { "cmap", "glyf", "head", "hhea", "hmtx", "loca", "maxp" };
    sfnt_table_t src[7];
    for (int i = 0; i < 7; i++) {
        memcpy(src[i].tag, tags[i], 4);
        if (memcmp(tags[i], "glyf", 4) == 0) {
            uint32_t glyf_len = 0;
            if (!find_sfnt_table(header, header_len, "glyf", &F->file_glyf_off, &glyf_len)) {
                return NULL;
            }
            F->file_glyf_len = glyf_len;
            src[i].offset = 0;
            src[i].length = TTF_GLYF_ARENA;
            continue;
        }
        if (!find_sfnt_table(
                header, header_len, tags[i], &src[i].offset, &src[i].length
            )) {
            ESP_LOGE(TAG, "missing table %.4s", tags[i]);
            return NULL;
        }
    }

    uint32_t cursor = 12 + 7 * 16;
    uint32_t dst_off[7];
    uint32_t total = cursor;
    for (int i = 0; i < 7; i++) {
        dst_off[i] = total;
        total = align4(total + src[i].length);
    }

    uint8_t* data = heap_caps_calloc(1, total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (data == NULL) return NULL;

    put_be32(data, 0x00010000);
    put_be16(data + 4, 7);
    put_be16(data + 6, 64);
    put_be16(data + 8, 2);
    put_be16(data + 10, 32);

    for (int i = 0; i < 7; i++) {
        uint8_t* rec = data + 12 + i * 16;
        memcpy(rec, src[i].tag, 4);
        put_be32(rec + 8, dst_off[i]);
        put_be32(rec + 12, src[i].length);
        if (memcmp(src[i].tag, "glyf", 4) == 0) continue;
        if (!copy_table(data, dst_off[i], src[i].offset, src[i].length)) {
            heap_caps_free(data);
            return NULL;
        }
    }

    F->work_loca_off = dst_off[5];
    F->work_glyf_off = dst_off[1];
    F->file_loca_len = src[5].length;
    F->file_loca = heap_caps_malloc(F->file_loca_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (F->file_loca == NULL) {
        heap_caps_free(data);
        return NULL;
    }
    memcpy(F->file_loca, data + F->work_loca_off, F->file_loca_len);

    uint8_t* head = data + dst_off[2];
    F->loca_long = be16(head + 50) != 0;
    uint8_t* maxp = data + dst_off[6];
    F->num_glyphs = be16(maxp + 4);
    return data;
}

static uint32_t decode_utf8(const char** cursor) {
    const uint8_t* p = (const uint8_t*)*cursor;
    if (p[0] == 0) return 0;
    if (p[0] < 0x80) {
        *cursor += 1;
        return p[0];
    }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *cursor += 2;
        return ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
    }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *cursor += 3;
        return ((uint32_t)(p[0] & 0x0F) << 12)
            | ((uint32_t)(p[1] & 0x3F) << 6)
            | (p[2] & 0x3F);
    }
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80
        && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        *cursor += 4;
        return ((uint32_t)(p[0] & 0x07) << 18)
            | ((uint32_t)(p[1] & 0x3F) << 12)
            | ((uint32_t)(p[2] & 0x3F) << 6)
            | (p[3] & 0x3F);
    }
    *cursor += 1;
    return 0xFFFD;
}

static int clamp_size(int size) {
    return size == TTF_SIZE_LARGE ? TTF_SIZE_LARGE : TTF_SIZE_SMALL;
}

static int size_to_px(int size) {
    return clamp_size(size) == TTF_SIZE_LARGE ? TTF_PIXEL_LARGE : TTF_PIXEL_SMALL;
}

static int clamp_px(int pixel_height) {
    if (pixel_height < 12) return 12;
    if (pixel_height > 120) return 120;
    return pixel_height;
}

/* ---- AJie 分数加粗 / AJie fractional embolden ----
 * c' = min(255, c + d·max(上下左右四邻))，d = bold/100 px。对一条直边：边界像素覆盖率 +d（≈边往外挪 d px），
 * 满墨内部不变，孤立的淡像素（四邻全空）不长；细笔画的半覆盖像素同时被加深，所以细字更“实”。
 * 和 FreeType FT_Bitmap_Embolden 一样是位图后处理，任何字体（含不可变字重的卡上字体）都能用。
 * c' = min(255, c + d·max4(neighbors)), d = bold/100 px. On a straight edge the boundary pixel gains +d
 * coverage (the edge moves out ~d px), solid interiors stay, isolated faint pixels do not grow, and the
 * half-covered pixels of thin strokes darken too. A bitmap post-pass like FreeType's FT_Bitmap_Embolden, so it
 * works on any font, including card fonts without a weight axis. */
static void ttf_embolden(uint8_t* bmp, int w, int h, uint8_t bold) {
    if (bold == 0 || w <= 0 || h <= 0) return;
    uint8_t* src = heap_caps_malloc((size_t)w * (size_t)h, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (src == NULL) return;
    memcpy(src, bmp, (size_t)w * (size_t)h);
    const int d = bold * 256 / 100;
    for (int y = 0; y < h; y++) {
        const uint8_t* r = src + (size_t)y * w;
        const uint8_t* up = y > 0 ? r - w : NULL;
        const uint8_t* dn = y + 1 < h ? r + w : NULL;
        uint8_t* o = bmp + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            int m = 0;
            if (x > 0 && r[x - 1] > m) m = r[x - 1];
            if (x + 1 < w && r[x + 1] > m) m = r[x + 1];
            if (up && up[x] > m) m = up[x];
            if (dn && dn[x] > m) m = dn[x];
            const int v = r[x] + ((m * d) >> 8);
            o[x] = (uint8_t)(v > 255 ? 255 : v);
        }
    }
    heap_caps_free(src);
}

/* ---- 字形缓存 / Glyph cache ---- */
static unsigned cache_bucket(uint32_t codepoint, int size) {
    return (unsigned)((codepoint * 33u + (uint32_t)size) % TTF_CACHE_BUCKETS);
}

// 新条目 calloc 后 prev/next 都是 NULL，但并不在链表里。若把「prev==NULL」
// 当成「我就是头」，会把整条 LRU 掐掉，只剩刚插入的那一个；unload / 超限
// 淘汰都只走 LRU，于是旧字形永远留在哈希桶里，换字体后还会被命中。
static void lru_detach(glyph_entry_t* entry) {
    if (entry->lru_prev != NULL) {
        entry->lru_prev->lru_next = entry->lru_next;
    } else if (F->lru_head == entry) {
        F->lru_head = entry->lru_next;
    }
    if (entry->lru_next != NULL) {
        entry->lru_next->lru_prev = entry->lru_prev;
    } else if (F->lru_tail == entry) {
        F->lru_tail = entry->lru_prev;
    }
    entry->lru_prev = NULL;
    entry->lru_next = NULL;
}

static void lru_touch(glyph_entry_t* entry) {
    if (F->lru_head == entry) return;
    lru_detach(entry);
    entry->lru_next = F->lru_head;
    if (F->lru_head != NULL) F->lru_head->lru_prev = entry;
    F->lru_head = entry;
    if (F->lru_tail == NULL) F->lru_tail = entry;
}

static void cache_reset(void) {
    size_t n = 0;
    for (unsigned i = 0; i < TTF_CACHE_BUCKETS; i++) {
        glyph_entry_t* entry = F->cache_buckets[i];
        F->cache_buckets[i] = NULL;
        while (entry != NULL) {
            glyph_entry_t* next = entry->hash_next;
            heap_caps_free(entry->bitmap);
            heap_caps_free(entry);
            entry = next;
            n++;
        }
    }
    F->lru_head = NULL;
    F->lru_tail = NULL;
    F->cache_bytes = 0;
    if (n > 0) {
        ESP_LOGI(TAG, "glyph cache dropped %u entries", (unsigned)n);
    }
}

static void cache_evict_one(void) {
    glyph_entry_t* victim = F->lru_tail;
    if (victim == NULL) return;
    lru_detach(victim);

    unsigned bucket = cache_bucket(victim->codepoint, victim->size);
    glyph_entry_t** slot = &F->cache_buckets[bucket];
    while (*slot != NULL) {
        if (*slot == victim) {
            *slot = victim->hash_next;
            break;
        }
        slot = &(*slot)->hash_next;
    }

    F->cache_bytes -= victim->bitmap_bytes + sizeof(*victim);
    heap_caps_free(victim->bitmap);
    heap_caps_free(victim);
}

static void cache_reserve(size_t extra) {
    while (F->lru_tail != NULL && F->cache_bytes + extra > F->cache_limit) {
        cache_evict_one();
    }
}

static uint8_t slot_bold(int size);

static glyph_entry_t* cache_lookup(uint32_t codepoint, int size) {
    unsigned bucket = cache_bucket(codepoint, size);
    const uint8_t bold = slot_bold(size);
    for (glyph_entry_t* entry = F->cache_buckets[bucket]; entry != NULL; entry = entry->hash_next) {
        if (entry->codepoint == codepoint && entry->size == (uint8_t)size
            && entry->weight == (uint16_t)F->current_weight && entry->bold == bold) {
            lru_touch(entry);
            return entry;
        }
    }
    return NULL;
}

static glyph_entry_t* rasterize_glyph(uint32_t codepoint, int pixel_height) {
    int gid = stbtt_FindGlyphIndex(&F->font_info, (int)codepoint);
    if (!pack_glyph_tree(gid)) return NULL;

    float scale = stbtt_ScaleForPixelHeight(&F->font_info, (float)pixel_height);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBox(&F->font_info, gid, scale, scale, &x0, &y0, &x1, &y1);

    int width = x1 - x0;
    int height = y1 - y0;
    if (width < 0) width = 0;
    if (height < 0) height = 0;
    // AJie 加粗：四周各留 1 px 给膨胀。/ AJie embolden: a 1 px border on every side for the dilation.
    const uint8_t bold = slot_bold(pixel_height);
    const int pad = bold > 0 && width > 0 && height > 0 ? 1 : 0;
    width += 2 * pad;
    height += 2 * pad;
    x0 -= pad;
    y0 -= pad;

    size_t bitmap_bytes = (size_t)width * (size_t)height;
    cache_reserve(bitmap_bytes + sizeof(glyph_entry_t));

    glyph_entry_t* entry = heap_caps_calloc(
        1, sizeof(*entry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
    );
    if (entry == NULL) return NULL;

    if (bitmap_bytes > 0) {
        entry->bitmap = heap_caps_malloc(
            bitmap_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
        );
        if (entry->bitmap == NULL) {
            heap_caps_free(entry);
            return NULL;
        }
        if (pad) {
            memset(entry->bitmap, 0, bitmap_bytes);
            stbtt_MakeGlyphBitmap(&F->font_info, entry->bitmap + width + 1, width - 2, height - 2, width,
                                  scale, scale, gid);
            ttf_embolden(entry->bitmap, width, height, bold);
        } else {
            stbtt_MakeGlyphBitmap(
                &F->font_info, entry->bitmap, width, height, width, scale, scale, gid
            );
        }
    }

    int advance = 0;
    int lsb = 0;
    stbtt_GetGlyphHMetrics(&F->font_info, gid, &advance, &lsb);

    entry->codepoint = codepoint;
    entry->size = (uint8_t)pixel_height;
    entry->weight = (uint16_t)F->current_weight;
    entry->bold = bold;
    entry->missing = gid == 0;
    entry->width = (int16_t)width;
    entry->height = (int16_t)height;
    entry->left = (int16_t)x0;
    entry->top = (int16_t)(-y0);
    entry->advance_x = (int16_t)lroundf(advance * scale);
    entry->bitmap_bytes = bitmap_bytes;

    unsigned bucket = cache_bucket(codepoint, pixel_height);
    entry->hash_next = F->cache_buckets[bucket];
    F->cache_buckets[bucket] = entry;
    F->cache_bytes += bitmap_bytes + sizeof(*entry);
    lru_touch(entry);
    return entry;
}

static const glyph_entry_t* get_glyph(uint32_t codepoint, int pixel_height) {
    if (!F->font_ready) return NULL;
    pixel_height = clamp_px(pixel_height);
    if (bench_on) bench.glyphs++;
    glyph_entry_t* entry = cache_lookup(codepoint, pixel_height);
    if (entry != NULL) {
        if (bench_on) bench.hits++;
        return entry;
    }
    if (bench_on) bench.misses++;
    int64_t t0 = bench_on ? esp_timer_get_time() : 0;
    entry = rasterize_glyph(codepoint, pixel_height);
    if (bench_on) bench.raster_us += esp_timer_get_time() - t0;
    return entry;
}

static void warm_text_io(int pixel_height, const char* text) {
    if (text == NULL || F->glyf_ram != NULL) return;
    F->touch_n = 0;
    const char* cursor = text;
    uint32_t cps[TTF_GATHER_MAX];
    int seen = 0;
    pixel_height = clamp_px(pixel_height);
    while (*cursor != '\0' && seen < TTF_GATHER_MAX) {
        uint32_t cp = decode_utf8(&cursor);
        if (cp == 0) break;
        bool dup = false;
        for (int i = 0; i < seen; i++) {
            if (cps[i] == cp) {
                dup = true;
                break;
            }
        }
        if (dup) continue;
        cps[seen++] = cp;
        if (cache_lookup(cp, pixel_height) != NULL) continue;
        int gid = stbtt_FindGlyphIndex(&F->font_info, (int)cp);
        if (gid < 0 || gid >= F->num_glyphs) continue;
        io_touch(F->file_glyf_off + file_glyph_off(gid), file_glyph_len(gid));
        if (F->gvar_ready && F->current_weight != F->wght_def && F->gvar_glyph_off != NULL) {
            uint32_t a = F->gvar_glyph_off[gid];
            uint32_t b = F->gvar_glyph_off[gid + 1];
            if (b > a) {
                io_touch(F->file_gvar_off + F->gvar_data_array_off + a, b - a);
            }
        }
    }
    io_flush_touches();
}

static int measure_width(int pixel_height, const char* text) {
    // 字宽只依赖已驻留的 cmap/hmtx；分页不读取轮廓、不生成整章位图。
    // Resident cmap/hmtx suffice for advances; pagination never reads outlines or rasterizes a chapter.
    float scale = stbtt_ScaleForPixelHeight(&F->font_info, (float)pixel_height);
    int width = 0;
    const char* cursor = text;
    while (*cursor != '\0') {
        uint32_t cp = decode_utf8(&cursor);
        int advance = 0, lsb = 0;
        int gid = stbtt_FindGlyphIndex(&F->font_info, (int)cp);
        if (gid == 0 && can_fallback(cp)) {
            // 缺字按兜底字体的步进量，和绘制一致。/ Missing glyphs use the fallback advance, matching drawing.
            fb_job_t job = { .advance_only = true };
            if (fallback_glyph(cp, pixel_height, &job)) {
                width += job.adv;
                continue;
            }
        }
        stbtt_GetGlyphHMetrics(&F->font_info, gid, &advance, &lsb);
        width += (int)lroundf(advance * scale);
    }
    return width;
}

/* ---- face 生命周期（调用方已持锁并设好 F）/ Face lifecycle (caller holds the lock and set F) ---- */
static void abandon_font_source(void) {
    if (F->font_fd >= 0) {
        close(F->font_fd);
        F->font_fd = -1;
    }
    F->font_mem = NULL;
    F->font_mem_len = 0;
}

static void face_reset_state(void) {
    F->font_fd = -1;
    F->font_file_pos = UINT32_MAX;
    F->packed_root = -1;
    F->packed_weight = -1;
    F->wght_min = TTF_WGHT_MIN;
    F->wght_def = TTF_WGHT_DEF;
    F->wght_max = TTF_WGHT_MAX;
    F->current_weight = TTF_WGHT_DEF;
    F->base_weight = TTF_WGHT_DEF;
}

// 卸掉字体并放掉 IO 缓冲；work 留着复用。/ Unload the font and free I/O buffers; keep work for reuse.
static void face_unload(void) {
    F->font_ready = false;
    cache_reset();
    io_unmap();
    io_reset();
    abandon_font_source();
    heap_caps_free(F->io_data);
    F->io_data = NULL;
    heap_caps_free(F->io_run_buf);
    F->io_run_buf = NULL;
    heap_caps_free(F->file_loca);
    F->file_loca = NULL;
    heap_caps_free(F->font_data);
    F->font_data = NULL;
    reset_variation();
    F->num_glyphs = 0;
    F->file_glyf_off = 0;
    F->file_glyf_len = 0;
    F->file_loca_len = 0;
    F->loca_long = false;
    F->raw_ascent_units = 0;
    F->font_path[0] = '\0';
    memset(&F->font_info, 0, sizeof(F->font_info));
    memset(F->size_metrics, 0, sizeof(F->size_metrics));
    face_reset_state();
}

static esp_err_t load_opened_font(void) {
    F->font_file_pos = UINT32_MAX;
    // 内置字体在 flash 里直接 memcpy，不要 SD 扇区槽。/ The built-in font is memcpy'd from flash; no SD slots.
    if (F->font_mem == NULL) io_ensure();
    io_reset();
    io_unmap();

    uint8_t header[12 + 32 * 16];
    if (!file_read_at(0, header, sizeof(header))) {
        abandon_font_source();
        return ESP_FAIL;
    }

    F->font_data = build_working_font(header, sizeof(header));
    if (F->font_data == NULL) {
        abandon_font_source();
        ESP_LOGE(TAG, "build working font failed");
        return ESP_ERR_NO_MEM;
    }

    try_map_table(
        F->file_glyf_off, F->file_glyf_len, &F->glyf_ram, &F->glyf_ram_off, &F->glyf_ram_len, "glyf"
    );

    load_variation(header, sizeof(header));
    if (F->gvar_ready && F->file_gvar_len > 0) {
        try_map_table(
            F->file_gvar_off, F->file_gvar_len,
            &F->gvar_ram, &F->gvar_ram_off, &F->gvar_ram_len, "gvar"
        );
    }

    if (!stbtt_InitFont(&F->font_info, F->font_data, 0)) {
        io_unmap();
        heap_caps_free(F->file_loca);
        heap_caps_free(F->font_data);
        F->file_loca = NULL;
        F->font_data = NULL;
        abandon_font_source();
        ESP_LOGE(TAG, "stbtt_InitFont failed");
        return ESP_ERR_INVALID_RESPONSE;
    }

    int raw_ascent = 0, raw_descent = 0, raw_gap = 0;
    stbtt_GetFontVMetrics(&F->font_info, &raw_ascent, &raw_descent, &raw_gap);
    F->raw_ascent_units = raw_ascent;
    const int pixel_heights[2] = { TTF_PIXEL_SMALL, TTF_PIXEL_LARGE };
    for (int i = 0; i < 2; i++) {
        F->size_metrics[i].scale = stbtt_ScaleForPixelHeight(&F->font_info, (float)pixel_heights[i]);
        F->size_metrics[i].ascent = (int)lroundf(raw_ascent * F->size_metrics[i].scale);
    }

    F->base_weight = F->current_weight;
    F->font_ready = true;
    ESP_LOGI(
        TAG, "%s %s, %d glyphs, glyf %u KB%s, gvar %u KB%s, working %u KB",
        F->glyf_ram != NULL ? "mapped" : "stream",
        F->font_path, F->num_glyphs,
        (unsigned)(F->file_glyf_len / 1024), F->glyf_ram != NULL ? " ram" : "",
        (unsigned)(F->file_gvar_len / 1024), F->gvar_ram != NULL ? " ram" : "",
        (unsigned)((F->file_loca_len + TTF_GLYF_ARENA) / 1024)
    );
    return ESP_OK;
}

static esp_err_t face_load_builtin(void) {
    face_unload();
    const uint8_t* mem = NULL;
    size_t mem_len = 0;
    if (!ajie_assets_find(AJIE_ASSET_FONT, &mem, &mem_len)) {
        ESP_LOGE(TAG, "builtin font unavailable: %s", ajie_assets_status_text(ajie_assets_status()));
        return ESP_ERR_NOT_FOUND;
    }
    if (!ensure_work()) return ESP_ERR_NO_MEM;
    F->font_mem = mem;
    F->font_mem_len = (uint32_t)mem_len;
    F->font_fd = -1;
    strlcpy(F->font_path, TTF_FONT_BUILTIN, sizeof(F->font_path));
    ESP_LOGI(TAG, "using builtin (%u KB)", (unsigned)(F->font_mem_len / 1024));
    esp_err_t err = load_opened_font();
    if (err != ESP_OK) face_unload();
    return err;
}

static esp_err_t face_load_file(const char* path) {
    face_unload();
    if (!ensure_work()) return ESP_ERR_NO_MEM;
    F->font_fd = open_font_file(path);
    if (F->font_fd < 0) {
        ESP_LOGW(TAG, "TTF missing: %s", path);
        face_unload();
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = load_opened_font();
    if (err != ESP_OK) face_unload();
    return err;
}

/* ---- 槽与锁 / Slots and locks ---- */
#define FACE_POOL 3
#define FACE_FB 2  // 内置兜底 / Built-in fallback
// 阅读槽字形缓存大些；系统槽只映射小表，把 PSRAM 留给阅读器。
// The reading slot gets the bigger cache; the system slot maps only small tables, leaving PSRAM to the reader.
#define TTF_CACHE_READ (1536u * 1024u)
#define TTF_CACHE_SYS (768u * 1024u)
#define TTF_CACHE_FB (256u * 1024u)
#define TTF_MAP_SYS (2560u * 1024u)

static ttf_face_t* s_pool[FACE_POOL];
static ttf_face_t* volatile s_map[TTF_SLOT_COUNT];
static int s_slot_wght[TTF_SLOT_COUNT];  // 0 = 跟随字体默认 / 0 = the font's default
static __thread uint8_t t_slot;          // 本任务当前槽，默认系统槽 / This task's slot, system by default
static SemaphoreHandle_t s_cfg;          // 换字体串行化 / Serializes font switching
static bool sd_suspended;                // 字体传输期间仅允许内置字体。/ Only built-in fonts while transferring font files.
static char s_bad[TTF_SLOT_COUNT][TTF_FONT_PATH_MAX];  // 打不开的设置字体，不再重试 / Saved fonts that failed; no retry

static ttf_face_t* face_new(void) {
    ttf_face_t* f = heap_caps_calloc(1, sizeof(*f), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (f == NULL) return NULL;
    f->lock = xSemaphoreCreateRecursiveMutex();
    if (f->lock == NULL) {
        heap_caps_free(f);
        return NULL;
    }
    ttf_face_t* prev = F;
    F = f;
    face_reset_state();
    F = prev;
    f->cache_limit = TTF_CACHE_READ;
    f->map_max = TTF_MAP_MAX;
    return f;
}

// 结构体和锁在第一次用时一次建好；之后绘制路径里不再分配，也不碰 s_cfg。
// Structs and locks are made once on first use; drawing never allocates them or touches s_cfg.
static bool pool_ready(void) {
    if (s_cfg == NULL) s_cfg = xSemaphoreCreateRecursiveMutex();
    if (s_cfg == NULL) return false;
    for (int i = 0; i < FACE_POOL; i++) {
        if (s_pool[i] == NULL) s_pool[i] = face_new();
        if (s_pool[i] == NULL) return false;
    }
    s_pool[FACE_FB]->cache_limit = TTF_CACHE_FB;
    return true;
}

static int clamp_slot(int slot) {
    return slot == TTF_SLOT_READ ? TTF_SLOT_READ : TTF_SLOT_SYS;
}

// 锁住本任务当前槽的 face 并设 F；槽没字体返回 NULL（F 不变）。
// Lock the face of this task's slot and set F; NULL (F unchanged) when the slot has no font.
static ttf_face_t* face_enter(ttf_face_t** prev) {
    *prev = F;
    const int slot = t_slot;
    for (int tries = 0; tries < 4; tries++) {
        ttf_face_t* f = s_map[slot];
        if (f == NULL) return NULL;
        xSemaphoreTakeRecursive(f->lock, portMAX_DELAY);
        // 拿锁期间槽可能被换走，换走了就重来。/ The slot may be remapped while waiting; retry if so.
        if (s_map[slot] == f) {
            F = f;
            const int w = s_slot_wght[slot];
            f->current_weight = w ? clamp_weight(w) : f->base_weight;
            return f;
        }
        xSemaphoreGiveRecursive(f->lock);
    }
    return NULL;
}

static void face_leave(ttf_face_t* prev) {
    ttf_face_t* f = F;
    F = prev;
    if (f != NULL) xSemaphoreGiveRecursive(f->lock);
}

// 在 face 上打开 path（内置或卡上）；失败时 face 为空。/ Open path on a face; the face is empty on failure.
static esp_err_t face_open(ttf_face_t* f, const char* path) {
    ttf_face_t* prev = F;
    xSemaphoreTakeRecursive(f->lock, portMAX_DELAY);
    F = f;
    f->fb_failed = false;
    esp_err_t err = ttf_font_path_is_builtin(path) ? face_load_builtin() : face_load_file(path);
    F = prev;
    xSemaphoreGiveRecursive(f->lock);
    return err;
}

static void face_release(ttf_face_t* f) {
    if (f == NULL) return;
    ttf_face_t* prev = F;
    xSemaphoreTakeRecursive(f->lock, portMAX_DELAY);
    F = f;
    if (F->font_ready || F->font_data != NULL) face_unload();
    f->fb_failed = false;
    F = prev;
    xSemaphoreGiveRecursive(f->lock);
}

static bool face_is_card(const ttf_face_t* f) {
    return f != NULL && f->font_ready && f->font_mem == NULL;
}

static bool face_has(const ttf_face_t* f, const char* path) {
    if (f == NULL || !f->font_ready) return false;
    if (ttf_font_path_is_builtin(path)) return f->font_mem != NULL;
    return f->font_mem == NULL && strcmp(f->font_path, path) == 0;
}

/* ---- 缺字兜底 / Missing-glyph fallback ---- */

static bool can_fallback(uint32_t cp) {
    if (F == NULL || F->font_mem != NULL || cp < 0x20 || cp == 0xFFFD) return false;
    const ttf_face_t* fb = s_pool[FACE_FB];
    return fb != NULL && !fb->fb_failed;
}

static void blit_glyph(
    uint8_t* framebuffer, const glyph_entry_t* glyph, int x, int y, uint8_t fg, const uint8_t* shade, uint8_t thr
);

// 卡上字体缺这个字时到内置字体里取；锁序永远是“卡上 face → 兜底 face”，兜底 face 不再拿别的锁。
// Take a glyph the card font lacks from the built-in one; lock order is always card face then fallback face,
// and the fallback face takes no other lock.
static bool fallback_glyph(uint32_t cp, int pixel_height, fb_job_t* job) {
    ttf_face_t* me = F;
    ttf_face_t* fb = s_pool[FACE_FB];
    if (me == NULL || fb == NULL || fb == me) return false;
    xSemaphoreTakeRecursive(fb->lock, portMAX_DELAY);
    F = fb;
    bool ok = !fb->fb_failed;
    if (ok && !fb->font_ready) {
        ok = face_load_builtin() == ESP_OK;
        if (!ok) fb->fb_failed = true;
    }
    if (ok) {
        fb->current_weight = clamp_weight(me->current_weight);
        int gid = stbtt_FindGlyphIndex(&fb->font_info, (int)cp);
        ok = gid > 0;
        if (ok && job->advance_only) {
            int advance = 0, lsb = 0;
            stbtt_GetGlyphHMetrics(&fb->font_info, gid, &advance, &lsb);
            job->adv = (int)lroundf(advance * stbtt_ScaleForPixelHeight(&fb->font_info, (float)pixel_height));
        } else if (ok) {
            const glyph_entry_t* g = get_glyph(cp, pixel_height);
            ok = g != NULL;
            if (ok) {
                job->adv = g->advance_x;
                job->top = g->top;
                job->below = (int)g->height - g->top;
                if (job->fb != NULL) blit_glyph(job->fb, g, job->x, job->y, job->fg, job->shade, job->thr);
            }
        }
    }
    F = me;
    xSemaphoreGiveRecursive(fb->lock);
    return ok;
}

/* ---- 公共接口：槽 / Public API: slots ---- */
int ttf_use_slot(int slot) {
    int prev = t_slot;
    t_slot = (uint8_t)clamp_slot(slot);
    return prev;
}

int ttf_current_slot(void) {
    return t_slot;
}

void ttf_scope_begin(ttf_scope_t* scope, int slot) {
    scope->prev_slot = ttf_use_slot(slot);
    ttf_face_t* prev = NULL;
    scope->face = face_enter(&prev);
    scope->prev_face = prev;
}

void ttf_scope_end(ttf_scope_t* scope) {
    if (scope->face != NULL) face_leave((ttf_face_t*)scope->prev_face);
    scope->face = NULL;
    ttf_use_slot(scope->prev_slot);
}

bool ttf_slot_ready(int slot) {
    const ttf_face_t* f = s_map[clamp_slot(slot)];
    return f != NULL && f->font_ready;
}

bool ttf_slot_is_builtin(int slot) {
    const ttf_face_t* f = s_map[clamp_slot(slot)];
    return f != NULL && f->font_ready && f->font_mem != NULL;
}

const char* ttf_slot_path(int slot) {
    static char path[TTF_SLOT_COUNT][TTF_FONT_PATH_MAX];
    slot = clamp_slot(slot);
    path[slot][0] = '\0';
    // 不拿 s_cfg：绘制中（持 face 锁）也可能来问路径，拿了会和换字体互锁。换字体只在主任务做。
    // No s_cfg here: callers may hold a face lock while drawing, which would deadlock against a switch.
    // Font switches happen on the main task only.
    const ttf_face_t* f = s_map[slot];
    if (f != NULL && f->font_ready) strlcpy(path[slot], f->font_path, sizeof(path[slot]));
    return path[slot];
}

const char* ttf_slot_display_name(int slot) {
    static char name[TTF_SLOT_COUNT][TTF_FONT_NAME_MAX];
    slot = clamp_slot(slot);
    if (!ttf_slot_ready(slot) || ttf_slot_is_builtin(slot)) return "内置";
    font_stem(ttf_slot_path(slot), name[slot], sizeof(name[slot]));
    return name[slot];
}

// 按码点截短，超出补“…”。/ Clip to a number of codepoints, appending "…" when cut.
static void clip_cp(char* out, size_t n, const char* s, int max_cp) {
    size_t i = 0;
    int cp = 0;
    while (s[i] != '\0' && cp < max_cp) {
        size_t step = 1;
        while ((s[i + step] & 0xC0) == 0x80) step++;
        i += step;
        cp++;
    }
    if (s[i] == '\0') {
        strlcpy(out, s, n);
        return;
    }
    if (i + 4 > n) i = n > 4 ? n - 4 : 0;
    while (i > 0 && (s[i] & 0xC0) == 0x80) i--;
    memcpy(out, s, i);
    strlcpy(out + i, "…", n - i);
}

void ttf_font_summary(char* out, size_t n) {
    char a[TTF_FONT_NAME_MAX], b[TTF_FONT_NAME_MAX];
    clip_cp(a, sizeof(a), ttf_slot_display_name(TTF_SLOT_READ), 5);
    clip_cp(b, sizeof(b), ttf_slot_display_name(TTF_SLOT_SYS), 4);
    snprintf(out, n, "阅读 %s · 系统 %s", a, b);
}

bool ttf_font_sys_fits(const char* path) {
    if (ttf_font_path_is_builtin(path)) return true;
    struct stat st;
    return stat(path, &st) == 0 && st.st_size > 0 && (uint64_t)st.st_size <= TTF_SYS_MAX_BYTES;
}

static void slot_tune(ttf_face_t* f, int slot) {
    f->cache_limit = slot == TTF_SLOT_READ ? TTF_CACHE_READ : TTF_CACHE_SYS;
    f->map_max = slot == TTF_SLOT_READ ? TTF_MAP_MAX : TTF_MAP_SYS;
}

// 槽换字体：同文件共享 face；失败先回原字体，再回内置。只在 s_cfg 下改 s_map。
// Switch a slot's font: the same file shares a face; on failure go back to the previous font, then built-in.
// s_map changes only under s_cfg.
static esp_err_t slot_open_locked(int slot, const char* path) {
    const bool builtin = ttf_font_path_is_builtin(path);
    if (!builtin && sd_suspended) return ESP_ERR_INVALID_STATE;
    if (!builtin && slot == TTF_SLOT_SYS && !ttf_font_sys_fits(path)) return ESP_ERR_INVALID_SIZE;

    const int other = slot == TTF_SLOT_READ ? TTF_SLOT_SYS : TTF_SLOT_READ;
    ttf_face_t* cur = s_map[slot];
    ttf_face_t* oth = s_map[other];
    if (face_has(cur, path)) return ESP_OK;
    if (face_has(oth, path)) {
        // 共享时阅读槽要大缓存。/ When shared, the reading slot wants the big cache.
        if (slot == TTF_SLOT_READ) oth->cache_limit = TTF_CACHE_READ;
        s_map[slot] = oth;
        s_slot_wght[slot] = 0;
        if (cur != NULL && cur != oth) face_release(cur);
        return ESP_OK;
    }

    char prev[TTF_FONT_PATH_MAX] = "";
    const bool cur_valid = cur != NULL && cur->font_ready;
    if (cur_valid) strlcpy(prev, cur->font_path, sizeof(prev));
    // 和另一槽共用或还没有 face 时另拿一个空的。/ Take the spare face when shared with the other slot or unset.
    ttf_face_t* target = cur;
    if (target == NULL || target == oth) {
        ttf_face_t* first = s_pool[slot == TTF_SLOT_SYS ? 0 : 1];
        ttf_face_t* second = s_pool[slot == TTF_SLOT_SYS ? 1 : 0];
        target = first != oth ? first : second;
    }
    slot_tune(target, slot);
    esp_err_t err = face_open(target, path);
    if (err == ESP_OK) {
        s_map[slot] = target;
        s_slot_wght[slot] = 0;
        // 原来共享的 face 只剩系统槽在用：缓存降到系统档（下次加字形时逐步淘汰）。
        // The formerly shared face now serves only the system slot: shrink its cache (evicted as glyphs arrive).
        if (cur != NULL && cur == oth && other == TTF_SLOT_SYS) cur->cache_limit = TTF_CACHE_SYS;
        return ESP_OK;
    }
    ESP_LOGW(TAG, "slot %d open %s: %s", slot, builtin ? TTF_FONT_BUILTIN : path, esp_err_to_name(err));

    if (target != cur) {
        // 原来共享的 face 没动过，留在原字体。/ The shared face was untouched; stay on the old font.
        face_release(target);
        if (cur_valid) return err;
    } else if (cur_valid && !ttf_font_path_is_builtin(prev) && strcmp(prev, path) != 0
               && face_open(target, prev) == ESP_OK) {
        return err;
    }
    // 回内置；另一槽已是内置就共享。/ Fall back to built-in, sharing it if the other slot already has it.
    if (face_has(oth, NULL)) {
        if (target != oth) face_release(target);
        s_map[slot] = oth;
    } else {
        slot_tune(target, slot);
        if (face_open(target, NULL) != ESP_OK) ESP_LOGE(TAG, "slot %d: built-in font failed too", slot);
        s_map[slot] = target;
    }
    s_slot_wght[slot] = 0;
    return err;
}

esp_err_t ttf_slot_open(int slot, const char* path) {
    if (!pool_ready()) return ESP_ERR_NO_MEM;
    slot = clamp_slot(slot);
    xSemaphoreTakeRecursive(s_cfg, portMAX_DELAY);
    esp_err_t err = slot_open_locked(slot, path);
    if (err == ESP_OK && !ttf_font_path_is_builtin(path)) s_bad[slot][0] = '\0';
    // 两槽都不是卡上字体时兜底 face 用不上，放掉。/ With no card font in either slot the fallback face is idle; free it.
    if (!face_is_card(s_map[TTF_SLOT_SYS]) && !face_is_card(s_map[TTF_SLOT_READ])) {
        face_release(s_pool[FACE_FB]);
    }
    xSemaphoreGiveRecursive(s_cfg);
    return err;
}

static const char* saved_path(int slot) {
    return slot == TTF_SLOT_READ ? app_settings_font_path() : app_settings_ui_font_path();
}

static void save_path(int slot, const char* path) {
    if (ttf_font_path_is_builtin(path)) path = "";
    if (slot == TTF_SLOT_READ) app_settings_set_font_path(path);
    else app_settings_set_ui_font_path(path);
}

esp_err_t ttf_slot_select(int slot, const char* path) {
    slot = clamp_slot(slot);
    esp_err_t err = ttf_slot_open(slot, path);
    if (err == ESP_OK) save_path(slot, path);
    return err;
}

bool ttf_font_any_sd(void) {
    return face_is_card(s_map[TTF_SLOT_SYS]) || face_is_card(s_map[TTF_SLOT_READ]);
}

static bool slot_needs_reload(int slot) {
    const char* want = saved_path(slot);
    if (ttf_font_path_is_builtin(want) || sd_suspended) return false;
    if (strcmp(s_bad[slot], want) == 0) return false;
    return !face_has(s_map[slot], want);
}

bool ttf_font_saved_pending(void) {
    return slot_needs_reload(TTF_SLOT_READ) || slot_needs_reload(TTF_SLOT_SYS);
}

bool ttf_font_reload_saved(void) {
    bool changed = false;
    // 阅读槽先开，整表映射优先给它。/ Open the reading slot first so it gets the whole-table map.
    const int order[2] = { TTF_SLOT_READ, TTF_SLOT_SYS };
    for (int k = 0; k < 2; k++) {
        const int slot = order[k];
        if (!slot_needs_reload(slot)) continue;
        char want[TTF_FONT_PATH_MAX];
        strlcpy(want, saved_path(slot), sizeof(want));
        esp_err_t err = ttf_slot_open(slot, want);
        if (err == ESP_OK) {
            changed = true;
        } else if (err != ESP_ERR_NOT_FOUND && err != ESP_ERR_INVALID_STATE) {
            // 文件在但打不开或太大：记下，等用户换设置。/ Present but unusable or too big: remember until the setting changes.
            strlcpy(s_bad[slot], want, sizeof(s_bad[slot]));
        }
    }
    return changed;
}

void ttf_font_forget_path(const char* path) {
    if (ttf_font_path_is_builtin(path)) return;
    for (int slot = 0; slot < TTF_SLOT_COUNT; slot++) {
        if (face_has(s_map[slot], path)) ttf_slot_open(slot, NULL);
        if (strcmp(saved_path(slot), path) == 0) save_path(slot, "");
    }
}

/* ---- 公共接口：旧的单字体名字 = 阅读槽 / Public API: legacy single-font names = reading slot ---- */
const char* ttf_font_path(void) {
    return ttf_slot_path(TTF_SLOT_READ);
}

bool ttf_font_path_is_builtin(const char* path) {
    return path == NULL || path[0] == '\0' || strcmp(path, TTF_FONT_BUILTIN) == 0;
}

bool ttf_font_is_builtin(void) {
    return ttf_slot_is_builtin(TTF_SLOT_READ);
}

const char* ttf_font_display_name(void) {
    if (ttf_slot_is_builtin(TTF_SLOT_READ)) return "内建";
    return ttf_slot_display_name(TTF_SLOT_READ);
}

esp_err_t ttf_font_open_builtin(void) {
    return ttf_slot_open(TTF_SLOT_READ, NULL);
}

esp_err_t ttf_font_open(const char* path) {
    return ttf_slot_open(TTF_SLOT_READ, path);
}

esp_err_t ttf_font_unload(void) {
    if (!pool_ready()) return ESP_ERR_NO_MEM;
    xSemaphoreTakeRecursive(s_cfg, portMAX_DELAY);
    esp_err_t err = ttf_slot_open(TTF_SLOT_READ, NULL);
    esp_err_t e2 = ttf_slot_open(TTF_SLOT_SYS, NULL);
    face_release(s_pool[FACE_FB]);
    xSemaphoreGiveRecursive(s_cfg);
    return err != ESP_OK ? err : e2;
}

esp_err_t ttf_font_suspend_sd(bool suspend) {
    if (!pool_ready()) return ESP_ERR_NO_MEM;
    xSemaphoreTakeRecursive(s_cfg, portMAX_DELAY);
    sd_suspended = suspend;
    // 传输期间可能换了字体文件，恢复后重新给坏文件一次机会。/ Files may have been replaced; give bad ones another try.
    if (!suspend) memset(s_bad, 0, sizeof(s_bad));
    esp_err_t err = ESP_OK;
    if (suspend && (ttf_font_any_sd() || !ttf_slot_ready(TTF_SLOT_SYS) || !ttf_slot_ready(TTF_SLOT_READ))) {
        err = ttf_font_unload();
    }
    xSemaphoreGiveRecursive(s_cfg);
    return err;
}

esp_err_t ttf_font_init(void) {
    if (!pool_ready()) return ESP_ERR_NO_MEM;
    xSemaphoreTakeRecursive(s_cfg, portMAX_DELAY);
    memset(s_bad, 0, sizeof(s_bad));
    // 每槽按设置打开；打不开就内置，卡挂好后 ttf_font_reload_saved 再试。
    // Open each slot from settings; built-in on failure, retried by ttf_font_reload_saved once the card is up.
    const int order[2] = { TTF_SLOT_READ, TTF_SLOT_SYS };
    for (int k = 0; k < 2; k++) {
        const int slot = order[k];
        const char* want = saved_path(slot);
        esp_err_t err = ttf_slot_open(slot, want);
        if (err == ESP_ERR_INVALID_SIZE || err == ESP_ERR_INVALID_RESPONSE || err == ESP_ERR_NO_MEM) {
            strlcpy(s_bad[slot], want, sizeof(s_bad[slot]));
        }
        if (!ttf_slot_ready(slot)) ttf_slot_open(slot, NULL);
    }
    xSemaphoreGiveRecursive(s_cfg);
    return ttf_slot_ready(TTF_SLOT_SYS) ? ESP_OK : ESP_FAIL;
}

/* ---- 公共接口：按本任务当前槽 / Public API: this task's current slot ---- */
bool ttf_font_ready(void) {
    return ttf_slot_ready(t_slot);
}

void ttf_set_weight(int wght) {
    const int slot = t_slot;
    ttf_face_t* prev;
    if (face_enter(&prev) == NULL) {
        s_slot_wght[slot] = wght;
        return;
    }
    s_slot_wght[slot] = clamp_weight(wght);
    F->current_weight = s_slot_wght[slot];
    face_leave(prev);
}

int ttf_get_weight(void) {
    ttf_face_t* prev;
    if (face_enter(&prev) == NULL) return s_slot_wght[t_slot] ? s_slot_wght[t_slot] : TTF_WGHT_DEF;
    const int w = F->current_weight;
    face_leave(prev);
    return w;
}

int ttf_ascender(int size) {
    return ttf_ascender_px(size_to_px(size));
}

int ttf_ascender_px(int pixel_height) {
    ttf_face_t* prev;
    if (face_enter(&prev) == NULL) return 0;
    int v = 0;
    if (F->font_ready) {
        pixel_height = clamp_px(pixel_height);
        v = (int)lroundf(
            F->raw_ascent_units * stbtt_ScaleForPixelHeight(&F->font_info, (float)pixel_height)
        );
    }
    face_leave(prev);
    return v;
}

void ttf_font_cache_clear(void) {
    for (int i = 0; i < FACE_POOL; i++) {
        ttf_face_t* f = s_pool[i];
        if (f == NULL) continue;
        ttf_face_t* prev = F;
        xSemaphoreTakeRecursive(f->lock, portMAX_DELAY);
        F = f;
        cache_reset();
        F->packed_root = -1;
        F->packed_weight = -1;
        io_reset();
        F = prev;
        xSemaphoreGiveRecursive(f->lock);
    }
}

void ttf_bench_begin(void) {
    memset(&bench, 0, sizeof(bench));
    bench_on = true;
    bench_start_us = esp_timer_get_time();
}

void ttf_bench_end(ttf_bench_stats_t* out) {
    bench_on = false;
    bench.total_us = esp_timer_get_time() - bench_start_us;
    if (out != NULL) *out = bench;
}

void ttf_measure_line(int size, const char* text, int* above, int* below) {
    ttf_measure_line_px(size_to_px(size), text, above, below);
}

void ttf_measure_line_px(
    int pixel_height, const char* text, int* above, int* below
) {
    int max_above = 0;
    int max_below = 0;
    ttf_face_t* prev;
    if (text != NULL && face_enter(&prev) != NULL) {
        if (F->font_ready) {
            pixel_height = clamp_px(pixel_height);
            warm_text_io(pixel_height, text);
            const char* cursor = text;
            while (*cursor != '\0') {
                uint32_t cp = decode_utf8(&cursor);
                const glyph_entry_t* glyph = get_glyph(cp, pixel_height);
                if (glyph == NULL) continue;
                int top = glyph->top;
                int under = (int)glyph->height - glyph->top;
                fb_job_t job = { 0 };
                if (glyph->missing && can_fallback(cp) && fallback_glyph(cp, pixel_height, &job)) {
                    top = job.top;
                    under = job.below;
                }
                if (top > max_above) max_above = top;
                if (under > max_below) max_below = under;
            }
        }
        face_leave(prev);
    }
    if (above != NULL) *above = max_above;
    if (below != NULL) *below = max_below;
}

int ttf_text_width_px(int pixel_height, const char* text) {
    if (text == NULL) return 0;
    ttf_face_t* prev;
    if (face_enter(&prev) == NULL) return 0;
    int w = F->font_ready ? measure_width(clamp_px(pixel_height), text) : 0;
    face_leave(prev);
    return w;
}

/* ---- AJie 出字清晰度：按槽的色调曲线、加粗、二值 / AJie text clarity: per-slot tone curve, embolden, binary ----
 * 见 ttf_font.h 的说明与 docs/DISPLAY-NOTES.md §5。预设经主机预览 tools/ttf_tone_preview 对比选定。
 * See ttf_font.h and docs/DISPLAY-NOTES.md §5. Presets were picked from tools/ttf_tone_preview comparisons. */
static const ttf_tone_t k_tone_preset[TTF_RENDER_COUNT] = {
    // lo   hi  gamma  bold  thr   bw
    { 0, 250, 72, 0, 128, false },    // 柔和：接近旧的 c^0.6，但最淡的绒边略收 / Soft: near the old c^0.6, faintest fringe trimmed
    { 24, 230, 80, 0, 120, false },   // 标准 / Standard
    { 56, 176, 100, 22, 112, false },  // 锐利 / Sharp
    { 0, 255, 100, 25, 112, true },   // 纯黑白 / Binary
};
static const char* const k_tone_name[TTF_RENDER_COUNT] = { "柔和", "标准", "锐利", "纯黑白" };

static ttf_tone_t s_tone[TTF_SLOT_COUNT];
/* AJie 按字号分档（只对预设模式生效，自定义色调不动）：小字（<=26 px）更粗更硬，中字（27~34）照预设，大字（>=35）略细。
 * 档内：加粗 += 增量、曲线下限/上限平移、伽马缩放、二值阈值平移。依据 docs/EINK-EXPERIENCE.md：小字笔画细，
 * 抗锯齿半灰像素占比高，墨水屏上更需要加粗和更硬的曲线；大标题笔画本身已粗，再加粗会糊成团。
 * Size tiers (presets only, custom tones untouched): small text (<=26 px) bolder and harder, mid text (27..34) as preset,
 * large text (>=35) slightly lighter. Per tier: embolden delta, curve lo/hi shift, gamma scale, binary threshold shift.
 * See docs/EINK-EXPERIENCE.md: small strokes are thin with many half-gray pixels and need more weight and a harder
 * curve; large headings are already heavy and more embolden clots them. */
#define SIZE_TIERS 3
static int size_tier(int px) { return px <= 26 ? 0 : px <= 34 ? 1 : 2; }
static int size_bold_delta(int px) {
    if (px <= 20) return 8;
    if (px <= 26) return 5;
    if (px <= 34) return 0;
    if (px <= 48) return -4;
    return -8;
}
static const int8_t k_tier_lo_shift[SIZE_TIERS] = { -6, 0, 6 };
static const uint8_t k_tier_gamma_pct[SIZE_TIERS] = { 88, 100, 108 };
static const int8_t k_tier_thr_shift[SIZE_TIERS] = { -6, 0, 8 };
static uint8_t s_tone_lut[TTF_SLOT_COUNT][SIZE_TIERS][256];  // 覆盖率 → 墨量 0..255（按字号档）/ Coverage to ink 0..255 (per size tier)
static uint8_t s_tone_mode[TTF_SLOT_COUNT];
static bool s_tone_ready;

static void tone_build(int slot) {
    const ttf_tone_t* t = &s_tone[slot];
    const bool preset = s_tone_mode[slot] < TTF_RENDER_COUNT;
    for (int tier = 0; tier < SIZE_TIERS; tier++) {
        int lo = t->lo, hi = t->hi, gpct = 100;
        if (preset) {
            lo += k_tier_lo_shift[tier];
            hi += k_tier_lo_shift[tier];
            gpct = k_tier_gamma_pct[tier];
            if (lo < 0) lo = 0;
            if (hi > 255) hi = 255;
            if (hi <= lo) hi = lo + 1 <= 255 ? lo + 1 : 255;
        }
        const float g = (float)t->gamma_x100 * (float)gpct / 10000.f;
        for (int c = 0; c < 256; c++) {
            int ink;
            if (c <= lo) ink = 0;
            else if (c >= hi) ink = 255;
            else ink = (int)(255.f * powf((float)(c - lo) / (float)(hi - lo), g) + 0.5f);
            s_tone_lut[slot][tier][c] = (uint8_t)(ink < 0 ? 0 : ink > 255 ? 255 : ink);
        }
    }
}

static void tone_apply(int slot, const ttf_tone_t* tone, uint8_t mode) {
    ttf_tone_t t = *tone;
    if (t.hi <= t.lo) t.hi = (uint8_t)(t.lo < 255 ? t.lo + 1 : 255);
    if (t.gamma_x100 < 20) t.gamma_x100 = 20;
    if (t.embolden_x100 > 60) t.embolden_x100 = 60;
    if (t.threshold == 0) t.threshold = 1;
    s_tone[slot] = t;
    s_tone_mode[slot] = mode;
    tone_build(slot);
}

static void tone_init(void) {
    if (s_tone_ready) return;
    s_tone_ready = true;
    tone_apply(TTF_SLOT_SYS, &k_tone_preset[TTF_RENDER_SHARP], TTF_RENDER_SHARP);
    tone_apply(TTF_SLOT_READ, &k_tone_preset[TTF_RENDER_STANDARD], TTF_RENDER_STANDARD);
}

static uint8_t slot_bold(int size) {
    tone_init();
    const int slot = clamp_slot(t_slot);
    int b = s_tone[slot].embolden_x100;
    if (s_tone_mode[slot] < TTF_RENDER_COUNT) {
        b += size_bold_delta(size);
        if (b < 0) b = 0;
        const int cap = s_tone[slot].embolden_x100 > 34 ? s_tone[slot].embolden_x100 : 34;  // 预设上限 0.34 px，小字别糊成团 / preset cap 0.34 px so small text does not clot
        if (b > cap) b = cap;
    }
    return (uint8_t)b;
}

// 二值阈值随字号档平移（只对预设模式）。/ Binary threshold shifted per size tier (presets only).
static uint8_t slot_thr(int size) {
    const int slot = clamp_slot(t_slot);
    int t = s_tone[slot].threshold;
    if (s_tone_mode[slot] < TTF_RENDER_COUNT) t += k_tier_thr_shift[size_tier(size)];
    return (uint8_t)(t < 1 ? 1 : t > 254 ? 254 : t);
}

void ttf_tone_preset(ttf_render_mode_t mode, ttf_tone_t* out) {
    if (out == NULL) return;
    *out = k_tone_preset[(unsigned)mode < TTF_RENDER_COUNT ? mode : TTF_RENDER_STANDARD];
}

void ttf_set_render_mode(int slot, ttf_render_mode_t mode) {
    tone_init();
    if ((unsigned)mode >= TTF_RENDER_COUNT) mode = TTF_RENDER_STANDARD;
    slot = clamp_slot(slot);
    if (s_tone_mode[slot] == (uint8_t)mode) return;
    tone_apply(slot, &k_tone_preset[mode], (uint8_t)mode);
}

ttf_render_mode_t ttf_get_render_mode(int slot) {
    tone_init();
    return (ttf_render_mode_t)s_tone_mode[clamp_slot(slot)];
}

void ttf_set_render_tone(int slot, const ttf_tone_t* tone) {
    if (tone == NULL) return;
    tone_init();
    tone_apply(clamp_slot(slot), tone, TTF_RENDER_COUNT);
}

void ttf_get_render_tone(int slot, ttf_tone_t* out) {
    tone_init();
    if (out != NULL) *out = s_tone[clamp_slot(slot)];
}

const char* ttf_render_mode_name(ttf_render_mode_t mode) {
    return (unsigned)mode < TTF_RENDER_COUNT ? k_tone_name[mode] : "自定义";
}

/* ---- 绘制 / Draw ---- */
// 一次绘制调用算一张“覆盖率 → 像素值”表（高 4 位是灰度，最低位 1 = 不画），贴字时不再逐像素除法。
// 量化四舍五入：旧实现 bg + ink·(fg-bg)/255 向背景截断，整体偏浅一级。
// One "coverage to pixel" table per draw call (high nibble is the gray, low bit 1 = skip), so blitting no longer
// divides per pixel. Quantization rounds; the old bg + ink*(fg-bg)/255 truncated toward the background.
static void shade_build(uint8_t shade[256], uint8_t fg, uint8_t bg, int size) {
    const uint8_t* lut = s_tone_lut[clamp_slot(t_slot)][size_tier(size)];
    const int span = (int)(fg & 0x0F) - (int)(bg & 0x0F);
    for (int c = 0; c < 256; c++) {
        const int ink = lut[c];
        if (ink == 0) { shade[c] = 0x01; continue; }
        const int num = ink * span;
        const int v = (int)(bg & 0x0F) + (num >= 0 ? (num + 127) / 255 : -((-num + 127) / 255));
        shade[c] = (uint8_t)(v << 4);
    }
}

static void blit_glyph(
    uint8_t* framebuffer, const glyph_entry_t* glyph, int x, int y, uint8_t fg, const uint8_t* shade, uint8_t thr
) {
    if (glyph->bitmap == NULL) return;
    const int x0 = x + glyph->left;
    for (int gy = 0; gy < glyph->height; gy++) {
        const int yy = y - glyph->top + gy;
        const uint8_t* row = glyph->bitmap + (size_t)gy * glyph->width;
        for (int gx = 0; gx < glyph->width; gx++) {
            const uint8_t alpha = row[gx];
            if (shade == NULL) {
                // 二值：覆盖率到阈值才落墨。/ Binary: ink only at or above the threshold.
                if (alpha < thr) continue;
                epd_draw_pixel(x0 + gx, yy, (uint8_t)(fg << 4), framebuffer);
            } else {
                const uint8_t v = shade[alpha];
                if (v & 0x01) continue;
                epd_draw_pixel(x0 + gx, yy, v, framebuffer);
            }
        }
    }
}

static void draw_text_impl(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg, bool bw
) {
    if (framebuffer == NULL || text == NULL) return;
    ttf_face_t* prev;
    if (face_enter(&prev) == NULL) return;
    if (!F->font_ready) {
        face_leave(prev);
        return;
    }
    tone_init();
    const ttf_tone_t* tone = &s_tone[clamp_slot(t_slot)];
    bw = bw || tone->bw;
    uint8_t shade[256];
    pixel_height = clamp_px(pixel_height);
    if (!bw) shade_build(shade, fg, bg, pixel_height);
    // fg == bg 时二值什么也不画（与旧行为一致）。/ Binary with fg == bg draws nothing (as before).
    const uint8_t thr = bw && fg == bg ? 0 : slot_thr(pixel_height);
    const bool skip_all = bw && fg == bg;
    warm_text_io(pixel_height, text);

    int cursor_x = x;
    if (align & EPD_DRAW_ALIGN_CENTER) {
        cursor_x = x - measure_width(pixel_height, text) / 2;
    } else if (align & EPD_DRAW_ALIGN_RIGHT) {
        cursor_x = x - measure_width(pixel_height, text);
    }

    const char* cursor = text;
    while (*cursor != '\0') {
        uint32_t cp = decode_utf8(&cursor);
        const glyph_entry_t* glyph = get_glyph(cp, pixel_height);
        if (glyph == NULL) continue;
        if (!skip_all && cp > 0x7f) s_draw_total++;
        if (glyph->missing && can_fallback(cp)) {
            fb_job_t job = { .fb = skip_all ? NULL : framebuffer, .x = cursor_x, .y = y, .fg = fg,
                             .shade = bw ? NULL : shade, .thr = thr };
            if (fallback_glyph(cp, pixel_height, &job)) {
                cursor_x += job.adv;
                continue;
            }
        }
        // 缺字：卡上字体和内置字体都没有，只能画方框（.notdef），计入缺字率。/ Missing in both the card font and the built-in one: the notdef box is drawn and counted.
        if (glyph->missing && !skip_all && cp > 0x7f) s_draw_miss++;
        if (!skip_all) blit_glyph(framebuffer, glyph, cursor_x, y, fg, bw ? NULL : shade, thr);
        cursor_x += glyph->advance_x;
    }
    face_leave(prev);
}

void ttf_draw_text(
    uint8_t* framebuffer, int x, int y, int size, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg
) {
    ttf_draw_text_px(framebuffer, x, y, size_to_px(size), text, align, fg, bg);
}

void ttf_draw_text_px(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg
) {
    draw_text_impl(framebuffer, x, y, pixel_height, text, align, fg, bg, false);
}

void ttf_draw_text_px_bw(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg
) {
    draw_text_impl(framebuffer, x, y, pixel_height, text, align, fg, bg, true);
}


/* ---- AJie 缺字统计与字体覆盖率 / AJie missing-glyph statistics and font coverage ----
 * 方案参考：缺字依次回退（卡上字体 → 内置字体 → 方框 .notdef）是 KOReader/MuPDF 等阅读器通用做法（MuPDF 随带 DroidSansFallback）。
 * Fallback order (card font -> built-in font -> notdef box) is the usual reader approach (MuPDF bundles DroidSansFallback). */
void ttf_miss_stats(uint32_t* missed, uint32_t* total) {
    if (missed) *missed = s_draw_miss;
    if (total) *total = s_draw_total;
}
void ttf_miss_reset(void) { s_draw_miss = s_draw_total = 0; }

// 在内存里的 cmap 子表中查码点，返回 gid（0 = 没有）。支持格式 4 与 12。/ Look a code point up in an in-memory cmap subtable (formats 4 and 12); 0 = absent.
static uint32_t cmap_lookup(const uint8_t* t, size_t len, uint32_t cp) {
    if (len < 8) return 0;
    const unsigned fmt = be16(t);
    if (fmt == 12) {
        const uint32_t n = be32(t + 12);
        if (16 + (size_t)n * 12 > len) return 0;
        uint32_t lo = 0, hi = n;
        while (lo < hi) {
            const uint32_t mid = (lo + hi) / 2;
            const uint8_t* g = t + 16 + (size_t)mid * 12;
            if (cp < be32(g)) hi = mid;
            else if (cp > be32(g + 4)) lo = mid + 1;
            else return be32(g + 8) + (cp - be32(g));
        }
        return 0;
    }
    if (fmt == 4 && cp <= 0xFFFF) {
        const unsigned seg = be16(t + 6) / 2;
        if (14 + (size_t)seg * 8 + 2 > len) return 0;
        const uint8_t* end = t + 14;
        const uint8_t* start = end + seg * 2 + 2;
        const uint8_t* delta = start + seg * 2;
        const uint8_t* range = delta + seg * 2;
        for (unsigned i = 0; i < seg; ++i) {
            if (cp > be16(end + i * 2)) continue;
            if (cp < be16(start + i * 2)) return 0;
            const unsigned ro = be16(range + i * 2);
            if (ro == 0) return (uint16_t)(cp + be16(delta + i * 2));
            const size_t off = (size_t)(range - t) + i * 2 + ro + (cp - be16(start + i * 2)) * 2;
            if (off + 2 > len) return 0;
            const unsigned gid = be16(t + off);
            return gid ? (uint16_t)(gid + be16(delta + i * 2)) : 0;
        }
    }
    return 0;
}

// 直接读字体文件的 cmap 估算覆盖率，不占用字体槽、不加载字形。返回 0..100，失败 -1。
// Estimate a font file's coverage straight from its cmap (no font slot, no glyphs loaded). 0..100, -1 on failure.
int ttf_font_file_coverage(const char* path, const char* sample_utf8) {
    if (!path || !sample_utf8 || ttf_font_path_is_builtin(path)) return -1;
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    int result = -1;
    uint8_t* cm = NULL;
    uint8_t head[16];
    uint32_t base = 0;
    if (fread(head, 1, 12, f) != 12) goto out;
    if (!memcmp(head, "ttcf", 4)) {
        uint8_t o[4];
        if (fseek(f, 12, SEEK_SET) || fread(o, 1, 4, f) != 4) goto out;
        base = be32(o);
        if (fseek(f, (long)base, SEEK_SET) || fread(head, 1, 12, f) != 12) goto out;
    }
    const unsigned ntab = be16(head + 4);
    uint32_t cmap_off = 0, cmap_len = 0;
    for (unsigned i = 0; i < ntab && i < 64; ++i) {
        uint8_t rec[16];
        if (fseek(f, (long)(base + 12 + i * 16), SEEK_SET) || fread(rec, 1, 16, f) != 16) goto out;
        if (!memcmp(rec, "cmap", 4)) { cmap_off = be32(rec + 8); cmap_len = be32(rec + 12); break; }
    }
    if (!cmap_off || cmap_len < 4 || cmap_len > 2u * 1024 * 1024) goto out;
    cm = heap_caps_malloc(cmap_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!cm || fseek(f, (long)cmap_off, SEEK_SET) || fread(cm, 1, cmap_len, f) != cmap_len) goto out;
    // 选子表：Unicode 全集（3,10 / 0,4+）优先，其次 BMP（3,1 / 0,3）。/ Prefer a full-Unicode subtable, then BMP.
    const unsigned nsub = be16(cm + 2);
    uint32_t pick = 0;
    int best = -1;
    for (unsigned i = 0; i < nsub && 4 + (i + 1) * 8 <= cmap_len; ++i) {
        const unsigned pid = be16(cm + 4 + i * 8), eid = be16(cm + 6 + i * 8);
        const uint32_t off = be32(cm + 8 + i * 8);
        int score = -1;
        if (pid == 3 && eid == 10) score = 4;
        else if (pid == 0 && eid >= 4) score = 3;
        else if (pid == 3 && eid == 1) score = 2;
        else if (pid == 0) score = 1;
        if (score > best && off < cmap_len) { best = score; pick = off; }
    }
    if (best < 0) goto out;
    int have = 0, all = 0;
    for (const char* c = sample_utf8; *c;) {
        const uint32_t cp = decode_utf8(&c);
        if (cp < 0x20) continue;
        ++all;
        if (cmap_lookup(cm + pick, cmap_len - pick, cp)) ++have;
    }
    result = all ? have * 100 / all : -1;
out:
    free(cm);
    fclose(f);
    return result;
}
