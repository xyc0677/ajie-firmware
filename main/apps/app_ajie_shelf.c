/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 书架：首页往左滑的那一屏，像实体书架——每层四本书立在一块实木隔板上，书脊一侧带投影，
 * 隔板下贴书名标签。上下滑翻层，往右滑回首页，点书开书。顶部切换“最近 / 书名”排序，
 * 下面一排分类标签（全部 / 各分类 / 未分类，放不下时“更多”），记住上次选择。
 * 长按书弹出小菜单：设置分类（选已有或用屏幕键盘新建英文名）/ 删除（再确认）/ 详情。
 * 分类来自书库子目录和手动标签，见 ajie_shelves.h。
 *
 * 2026 增补：三种视图一键轮换——封面（3×2 大封面，书名 + “已读 38%” + 进度条，最近读的那本带“正在读”角标）/
 * 列表（每行书名、作者、进度）/ 书架（原来的 4×3 紧凑书架）；状态胶囊 最近 / 全部 / 在读 / 读完；排序 按阅读 / 按书名 / 按时间
 * （文件修改时间）；搜索支持书名全拼、拼音首字母、汉字（read_pico_search 的离线拼音表）。视图记在 NVS。
 * Added: three views cycled by one tap — covers (3x2 large covers, title + "read 38%" + progress bar, the last
 * read book wears a "Reading" badge) / list (title, author, progress per row) / shelf (the old compact 4x3); status capsules
 * Recent / All / Reading / Finished; sort by read / title / time (file mtime); search by pinyin, initials or hanzi
 * (read_pico_search's offline table). The view is remembered in NVS.
 *
 * 2026 整理增补：标题行“整理”键——多选后批量改分类、管理分类（上移/下移/改名/删除，顺序记在 shelves.json）；视图键轮换里多了“作者”“系列”
 * 分组视图（点一组列出这个作者/系列的书，按书名里的册序号自然排序）。
 * Added organizing: an "Organize" chip on the title row opens multi-select (batch category change) and the category manager
 * (move up/down, rename, delete; the order lives in shelves.json); the view chip also cycles two group views, Author and Series
 * (tap a group to list its books, naturally sorted by the volume number in the title).
 *
 * AJie shelf: the screen left of home, styled as a real bookshelf — four books stand on each solid
 * plank with a spine-side shadow and a title label under the plank. Swipe up/down for more shelves,
 * right to go home, tap a book to open it. Toggle Recent / Title sort at the top, with a row of
 * category tabs below (All / each category / Uncategorized, "More" when they overflow); the choice is
 * remembered. Long-press a book for a small menu: Set category (pick one or type a new English name on
 * the on-screen keyboard) / Delete (confirmed) / Details. Categories come from library subfolders
 * and manual tags; see ajie_shelves.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ajie_i18n.h"
#include "ajie_common.h"
#include "book_formats.h"
#include "ajie_lunar.h"
#include "ajie_prefs.h"
#include "ajie_shelves.h"
#include "ajie_guard.h"
#include "ajie_textinput.h"
#include "ajie_ui.h"
#include "display.h"
#include "app.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "read_pico_search.h"
#include "read_pico_sd.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ajie_notes_export.h"
#include "ui_menu.h"

#define TAB_Y 146
#define TAB_H 52
#define TAB_MAX 12
#define PLANK_H 16
#define BOTTOM_LIMIT (AJ_H - 56)
#define LIST_ROW_H 104

typedef enum { VIEW_COVER = 0, VIEW_LIST, VIEW_SHELF, VIEW_COUNT } view_t;
typedef enum { ST_RECENT = 0, ST_ALL, ST_READING, ST_DONE, ST_COUNT } status_t;

typedef enum { O_NONE = 0, O_MENU, O_DELETE, O_DETAIL, O_PICK, O_FILTER, O_ORG, O_CATMGR, O_CATDEL } overlay_t;
typedef enum { G_NONE = 0, G_AUTHOR, G_SERIES } gmode_t;

static int s_view = VIEW_COVER;
static int s_stat = ST_ALL;
static char s_query[48];      ///< 搜索词（空 = 不搜）/ Search text (empty = none)
static int s_gmode;           ///< 分组视图 gmode_t / Group view
static int s_gopen = -1;      ///< 已点开的分组序号，-1 = 在分组列表 / Opened group, -1 = on the group list
static char s_gname[64];      ///< 点开的分组名 / Name of the opened group
static bool s_batch;          ///< 多选模式 / Multi-select mode
static uint8_t* s_sel;        ///< 多选：按书库序号记是否选中（PSRAM）/ Multi-select flags by library index (PSRAM)
static int s_selc;            ///< 已选本数 / Selected count
static int s_cat_sel = -1;    ///< 分类管理里当前操作的分类 / Category being acted on in the manager
static bool s_cat_new_only;   ///< 输入页新建分类只建不放书 / The input page creates the category without placing a book
static bool s_return_mgr;     ///< 输入页回来后重开分类管理 / Reopen the category manager after the input page
static bool s_batch_keep;     ///< 输入页回来后保留多选 / Keep multi-select after the input page
static EpdRect s_area;        ///< 局部刷新区域 / Area for APP_REDRAW_AREA

static int s_page;
static bool s_scanned;
static char s_toast[96];
static bool s_pending;
static overlay_t s_ov;
static int s_target = -1;     ///< 菜单对应的书库序号 / Library index the menu acts on
static int* s_map;            ///< 当前筛选下可见书的书库序号（PSRAM）/ Library indices passing the filter (PSRAM)
static int s_mapn;
static int s_list_page;       ///< 分类列表翻页 / Category list page

// 分类标签条：值为筛选（AJ_SHELF_ALL / NONE / 下标），-3 = 更多。/ Tab strip values: filter, -3 = More.
#define TAB_MORE (-3)
static EpdRect s_tab_r[TAB_MAX];
static int s_tab_v[TAB_MAX];
static int s_tab_n;

#define DLG_W (AJ_W - 2 * AJ_MARGIN)

/* ---- 筛选 / Filter ---- */

// 状态筛选：在读 = 读过且没读完；读完 = 进度到顶。/ Status: reading = started and unfinished; finished = progress at the end.
static bool status_ok(const aj_book_t* b, int st) {
    switch (st) {
        case ST_RECENT: return b->recent > 0;
        case ST_READING: return b->has_progress && b->pct > 0 && b->pct < 99;
        case ST_DONE: return b->has_progress && b->pct >= 99;
        default: return true;
    }
}

static bool book_ok(const aj_book_t* b, int f) {
    if (!b || !ajie_shelves_match(b, f) || !ajie_guard_book_ok(b)) return false;  // AJie 儿童模式只列允许的分类 / kid mode: allowed categories only
    if (!status_ok(b, s_stat)) return false;
    if (s_query[0] && !read_pico_search_match(b->title, s_query) && !(b->author[0] && read_pico_search_match(b->author, s_query)) &&
        !(b->series[0] && read_pico_search_match(b->series, s_query))) return false;
    return true;
}

static void rebuild_groups(int f);
static void shelf_search_done(const char* text, bool ok);
static void shelf_newcat_done(const char* text, bool ok);
static void shelf_rename_done(const char* text, bool ok);
static int book_cmp(const void* a, const void* b);
static const char* group_key(const aj_book_t* b);

static void clear_selection(void) {
    if (s_sel) memset(s_sel, 0, AJ_LIBRARY_MAX);
    s_selc = 0;
}

static void rebuild(void) {
    if (!s_map) s_map = heap_caps_malloc(sizeof(int) * AJ_LIBRARY_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_mapn = 0;
    if (!s_map) return;
    const int f = ajie_shelves_filter();
    const int n = ajie_library_count();
    if (s_gmode != G_NONE) {
        if (s_gopen < 0) { rebuild_groups(f); return; }
        // 点开的分组：这个作者/系列的全部书，按册序号自然排序。/ An opened group: all its books, naturally sorted by volume.
        for (int i = 0; i < n; i++) {
            const aj_book_t* b = ajie_library_at(i);
            if (b && ajie_guard_book_ok(b) && !strcmp(group_key(b), s_gname)) s_map[s_mapn++] = i;
        }
        qsort(s_map, (size_t)s_mapn, sizeof(int), book_cmp);
        return;
    }
    if (s_stat == ST_RECENT) {
        // “最近”总是按最近阅读排，不受下面的排序影响。/ "Recent" always follows reading recency, whatever the sort chip says.
        for (int k = 0; k < n; k++) {
            const aj_book_t* b = ajie_library_recent(k);
            const int i = b ? ajie_library_index(b) : -1;
            if (i >= 0 && book_ok(b, f)) s_map[s_mapn++] = i;
        }
        return;
    }
    for (int i = 0; i < n; i++) {
        const aj_book_t* b = ajie_library_at(i);
        if (book_ok(b, f)) s_map[s_mapn++] = i;
    }
}

static int lib_index(int pos) { return pos >= 0 && pos < s_mapn ? s_map[pos] : -1; }

/* ---- 分组（作者 / 系列）/ Groups (author / series) ---- */

static bool in_group(void) { return s_gmode != G_NONE; }
static bool group_list(void) { return s_gmode != G_NONE && s_gopen < 0; }

typedef struct {
    char name[64];
    uint16_t count, done;
    uint32_t pct_sum;
} grp_t;
static grp_t* s_grp;  // PSRAM
static int s_ngrp;
#define GRP_NONE_AUTHOR "未知作者"
#define GRP_NONE_SERIES "（无系列）"

static const char* group_key(const aj_book_t* b) {
    if (s_gmode == G_AUTHOR) return b->author[0] ? b->author : GRP_NONE_AUTHOR;
    return b->series[0] ? b->series : GRP_NONE_SERIES;
}

static int grp_cmp(const void* a, const void* b) {
    const grp_t* x = a;
    const grp_t* y = b;
    const char* none = s_gmode == G_AUTHOR ? GRP_NONE_AUTHOR : GRP_NONE_SERIES;
    const bool xn = !strcmp(x->name, none), yn = !strcmp(y->name, none);
    if (xn != yn) return xn ? 1 : -1;  // “未知/无系列”放最后 / the "unknown" group goes last
    if (x->count != y->count) return (int)y->count - (int)x->count;
    return strcmp(x->name, y->name);
}

static void rebuild_groups(int f) {
    if (!s_grp) s_grp = heap_caps_calloc(AJ_LIBRARY_MAX, sizeof(grp_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_ngrp = 0;
    if (!s_grp) return;
    const int n = ajie_library_count();
    for (int i = 0; i < n; i++) {
        const aj_book_t* b = ajie_library_at(i);
        if (!b || !ajie_shelves_match(b, f) || !ajie_guard_book_ok(b)) continue;
        if (s_stat != ST_RECENT && !status_ok(b, s_stat)) continue;
        if (s_query[0] && !read_pico_search_match(b->title, s_query) && !(b->author[0] && read_pico_search_match(b->author, s_query)) &&
            !(b->series[0] && read_pico_search_match(b->series, s_query))) continue;
        const char* key = group_key(b);
        int g = -1;
        for (int k = 0; k < s_ngrp; k++) if (!strcmp(s_grp[k].name, key)) { g = k; break; }
        if (g < 0) {
            if (s_ngrp >= AJ_LIBRARY_MAX) continue;
            g = s_ngrp++;
            memset(&s_grp[g], 0, sizeof(grp_t));
            snprintf(s_grp[g].name, sizeof(s_grp[g].name), "%s", key);
        }
        s_grp[g].count++;
        if (b->has_progress && b->pct >= 99) s_grp[g].done++;
        s_grp[g].pct_sum += b->has_progress ? b->pct : 0;
    }
    qsort(s_grp, (size_t)s_ngrp, sizeof(grp_t), grp_cmp);
}

// 书名里的册序号：阿拉伯数字，或“第三册”“二十卷”这类紧挨 第/册/卷/部/集 的汉字数字；没有返回 -1。
// The volume number in a title: Arabic digits, or Chinese numerals next to 第/册/卷/部/集 (e.g. 第三册); -1 when none.
static int cn_digit(const char* p, int* val) {  // 返回字节数，0 = 不是汉字数字 / returns bytes, 0 = not a numeral
    static const char* const d[] = { "零", "一", "二", "三", "四", "五", "六", "七", "八", "九" };
    if (!strncmp(p, "〇", 3)) { *val = 0; return 3; }
    if (!strncmp(p, "两", 3)) { *val = 2; return 3; }
    for (int i = 0; i < 10; i++) if (!strncmp(p, d[i], 3)) { *val = i; return 3; }
    if (!strncmp(p, "十", 3)) { *val = -10; return 3; }
    if (!strncmp(p, "百", 3)) { *val = -100; return 3; }
    return 0;
}

static int nat_num(const char* t) {
    for (const char* p = t; *p; ) {
        if (*p >= '0' && *p <= '9') {
            int v = 0, n = 0;
            while (*p >= '0' && *p <= '9' && n < 6) { v = v * 10 + (*p - '0'); p++; n++; }
            return v;
        }
        int dummy;
        if (cn_digit(p, &dummy)) {
            const char* q = p;
            int total = 0, cur = 0, used = 0, v;
            while (cn_digit(q, &v)) {
                if (v == -10) { total += (cur ? cur : 1) * 10; cur = 0; }
                else if (v == -100) { total += (cur ? cur : 1) * 100; cur = 0; }
                else cur = v;
                q += 3;
                used++;
            }
            total += cur;
            const bool after = !strncmp(q, "册", 3) || !strncmp(q, "卷", 3) || !strncmp(q, "部", 3) || !strncmp(q, "集", 3) || !strncmp(q, "本", 3);
            const bool before = p >= t + 3 && !strncmp(p - 3, "第", 3);
            if ((after || before) && used > 0) return total;
            p = q;
            continue;
        }
        p += ((unsigned char)*p >= 0xe0) ? 3 : ((unsigned char)*p >= 0xc0) ? 2 : 1;
    }
    return -1;
}

static int book_cmp(const void* a, const void* b) {
    const aj_book_t* x = ajie_library_at(*(const int*)a);
    const aj_book_t* y = ajie_library_at(*(const int*)b);
    if (!x || !y) return 0;
    if (s_gmode == G_AUTHOR) {  // 作者分组：先按系列，再按册序号 / author group: by series, then volume
        const bool xs = x->series[0] != 0, ys = y->series[0] != 0;
        if (xs != ys) return xs ? -1 : 1;
        const int c = strcmp(x->series, y->series);
        if (c) return c;
    }
    const int nx = nat_num(x->title), ny = nat_num(y->title);
    if (nx >= 0 && ny >= 0 && nx != ny) return nx - ny;
    return strcmp(x->title, y->title);
}

/* ---- 版面：随视图变化 / Geometry per view ---- */

static bool has_cats(void) { return ajie_shelves_count() > 0; }
#define TAB2_Y (TAB_Y + 60)
// 内容区上沿：状态行之下，有分类时再让出一行。/ Content top: below the status row, one more row when categories exist.
static int top_y(void) { return has_cats() ? 284 : 226; }
// 列表式：列表视图和分组列表都是一行一项。/ List-like: the list view and the group list are one item per row.
static bool list_like(void) { return s_view == VIEW_LIST || group_list(); }
static int cols(void) { return list_like() ? 1 : s_view == VIEW_COVER ? 3 : 4; }
static int cw(void) { return s_view == VIEW_COVER ? 192 : 134; }
static int ch(void) { return s_view == VIEW_COVER ? 268 : 188; }
static int row_h(void) {
    if (list_like()) return LIST_ROW_H;
    const int nrows = s_view == VIEW_COVER ? 2 : 3;
    const int h = (BOTTOM_LIMIT - top_y()) / nrows;
    const int cap = s_view == VIEW_COVER ? 430 : 318;
    return h > cap ? cap : h;
}
static int rows(void) { return list_like() ? (BOTTOM_LIMIT - top_y()) / LIST_ROW_H : s_view == VIEW_COVER ? 2 : 3; }
static int per_page(void) { return cols() * rows(); }
static int item_count(void) { return group_list() ? s_ngrp : s_mapn; }
static int pages(void) { return item_count() ? (item_count() + per_page() - 1) / per_page() : 1; }
static int gap_x(void) { return cols() > 1 ? (AJ_W - 2 * AJ_MARGIN - cols() * cw()) / (cols() - 1) : 0; }

static int plank_y(int row) { return top_y() + row * row_h() + 22 + ch(); }

static EpdRect cell_cover(int slot) {
    if (list_like()) return (EpdRect){ AJ_MARGIN, top_y() + slot * LIST_ROW_H, AJ_W - 2 * AJ_MARGIN, LIST_ROW_H };
    const int row = slot / cols(), col = slot % cols();
    return (EpdRect){ AJ_MARGIN + col * (cw() + gap_x()), plank_y(row) - ch(), cw(), ch() };
}

// 整理 / 搜索 / 视图 三个小按钮（标题行右侧）。/ Organize, search and view chips on the title row.
#define CH_ORG 0
#define CH_SEARCH 1
#define CH_VIEW 2
static EpdRect chip_rect(int i) {
    return (EpdRect){ AJ_W - AJ_MARGIN - (3 - i) * 100 + 8, AJ_STATUS_H + 30, 92, 48 };
}
// 状态胶囊和排序键（第二行）。/ Status capsules and the sort chip (second row).
static EpdRect stat_rect(int i) { return (EpdRect){ AJ_MARGIN + i * 102, TAB_Y, 92, 48 }; }
static EpdRect sort_rect(void) { return (EpdRect){ AJ_W - AJ_MARGIN - 124, TAB_Y, 124, 48 }; }

static void chip(uint8_t* fb, EpdRect r, const char* label, bool on) {
    const int rad = aj_style() == 0 ? 0 : 24;
    if (on) aj_round_fill(fb, r, rad, AJ_INK);
    else aj_round_stroke(fb, r, rad, 2, AJ_INK);
    int px = AJ_PX_SMALL;  // 英文或大字号下标签变宽：缩小到放进胶囊 / English or the large UI widens labels: shrink to fit
    while (px > 18 && aj_text_w(px, label, on) > r.width - 12) px -= 2;
    aj_text_center_t(fb, r.x + r.width / 2, r.y + (r.height - px) / 2 - 3, px, label, on, on ? 15 : AJ_T_INK, on ? 0 : 15);
}

static void draw_plank(uint8_t* fb, int y) {
    // 隔板：粗黑条 + 下沿浅一档的“厚度”。/ Plank: a thick black bar with a lighter lip.
    const int x0 = AJ_MARGIN - 18, w = AJ_W - 2 * (AJ_MARGIN - 18);
    aj_fill(fb, (EpdRect){ x0, y, w, PLANK_H }, AJ_INK);
    aj_fill(fb, (EpdRect){ x0 + 6, y + PLANK_H, w - 12, 6 }, AJ_LINE);
}

// 柜体：顶板和两侧板，从顶板一直到最下一层隔板。/ Cabinet: top board and side panels down to the last plank.
static void draw_cabinet(uint8_t* fb) {
    const int x0 = AJ_MARGIN - 18, w = AJ_W - 2 * (AJ_MARGIN - 18);
    const int top = top_y() - 6, bottom = plank_y(rows() - 1) + PLANK_H;
    aj_fill(fb, (EpdRect){ x0, top, w, 10 }, AJ_INK);
    aj_fill(fb, (EpdRect){ x0, top, 8, bottom - top }, AJ_INK);
    aj_fill(fb, (EpdRect){ x0 + w - 8, top, 8, bottom - top }, AJ_INK);
}

static void draw_chips_top(uint8_t* fb);
static void draw_subtitle(uint8_t* fb) {
    char sub[96];
    if (s_batch) snprintf(sub, sizeof(sub), aj_tr("已选 %d 本"), s_selc);
    else if (group_list()) snprintf(sub, sizeof(sub), aj_tr("%d 组"), s_ngrp);
    else if (s_query[0]) snprintf(sub, sizeof(sub), "搜「%.12s」· %d 本", s_query, s_mapn);
    else snprintf(sub, sizeof(sub), aj_tr("%d 本 · %d/%d"), s_mapn, s_page + 1, pages());
    const int sx = AJ_MARGIN + aj_text_w(AJ_PX_H1, "书架", true) + 20;
    aj_text_fit_t(fb, sx, AJ_STATUS_H + 50, chip_rect(CH_ORG).x - 8 - sx, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
}

// 多选时只重画标题行右侧（本数 + 三个键），配合局部刷新。/ In multi-select only the right of the title row is repainted, for partial refresh.
static EpdRect draw_head_state(uint8_t* fb) {
    const int sx = AJ_MARGIN + aj_text_w(AJ_PX_H1, "书架", true) + 20;
    const EpdRect r = { sx, AJ_STATUS_H + 24, AJ_W - sx, 66 };
    aj_fill(fb, r, AJ_WHITE);
    draw_subtitle(fb);
    draw_chips_top(fb);
    return r;
}

static void draw_chips_top(uint8_t* fb) {
    static const char* const view_names[VIEW_COUNT] = { "封面", "列表", "书架" };
    if (s_batch) {  // 多选：取消 / 全选 / 移入分类 / Multi-select: cancel, all, move
        chip(fb, chip_rect(CH_ORG), "取消", false);
        chip(fb, chip_rect(CH_SEARCH), s_selc ? "清空" : "全选", false);
        chip(fb, chip_rect(CH_VIEW), "移入", s_selc > 0);
    } else {
        chip(fb, chip_rect(CH_ORG), "整理", false);
        chip(fb, chip_rect(CH_SEARCH), "搜索", s_query[0] != 0);
        chip(fb, chip_rect(CH_VIEW), s_gmode == G_AUTHOR ? "作者" : s_gmode == G_SERIES ? "系列" : view_names[s_view], in_group());
    }
}

static void draw_chips(uint8_t* fb) {
    static const char* const stat_names[ST_COUNT] = { "最近", "全部", "在读", "读完" };
    static const char* const sort_names[AJ_SORT_COUNT] = { "按阅读", "按书名", "按时间" };
    draw_chips_top(fb);
    if (in_group() && s_gopen >= 0) return;  // 点开分组后第二行换成返回条 / Inside a group the second row becomes a back bar
    for (int i = 0; i < ST_COUNT; i++) chip(fb, stat_rect(i), stat_names[i], s_stat == i);
    // “最近”按阅读时间排，排序键不起作用，画成空框提示。/ "Recent" is ordered by reading time; the sort chip does not apply.
    chip(fb, sort_rect(), sort_names[ajie_prefs_sort() < AJ_SORT_COUNT ? ajie_prefs_sort() : 0], false);
}

static void filter_label(int v, char* out, size_t cap) {
    if (v == AJ_SHELF_ALL) snprintf(out, cap, "全部");
    else if (v == AJ_SHELF_NONE) snprintf(out, cap, "未分类");
    else if (v == TAB_MORE) snprintf(out, cap, "更多…");
    else if (!ajie_shelves_name(v, out, cap)) out[0] = 0;
}

static int tab_w(int v) {
    char l[AJ_SHELF_NAME_MAX];
    filter_label(v, l, sizeof(l));
    int w = aj_text_w(AJ_PX_SMALL, l, false) + 36;
    return w > 240 ? 240 : w;
}

// 标签条：全部、（选中的分类若排不到就放在全部后面）、其余分类、未分类；放不下最后一格换成“更多”。
// Tab strip: All, (the selected category right after All if it would not fit), the others, Uncategorized;
// the last slot becomes "More" when they overflow.
static void layout_tabs(void) {
    s_tab_n = 0;
    const int nc = ajie_shelves_count();
    if (nc == 0) return;
    const int sel = ajie_shelves_filter();
    int order[AJ_SHELF_MAX + 2], n = 0;
    order[n++] = AJ_SHELF_ALL;
    for (int i = 0; i < nc && n < AJ_SHELF_MAX + 1; i++) order[n++] = i;
    order[n++] = AJ_SHELF_NONE;
    const int right = AJ_W - AJ_MARGIN, gap = 10, more_w = tab_w(TAB_MORE);
    // 先看能不能全部排下。/ First check whether everything fits.
    int total = 0;
    for (int i = 0; i < n; i++) total += tab_w(order[i]) + gap;
    const bool overflow = total - gap > right - AJ_MARGIN;
    int x = AJ_MARGIN;
    bool sel_shown = false;
    for (int k = 0; k < n && s_tab_n < TAB_MAX - 1; k++) {
        int v = order[k];
        if (overflow && k == 1 && sel >= 0) {
            // 选中的分类先占位。/ The selected category takes the second slot.
            const int w = tab_w(sel);
            if (x + w + gap + more_w <= right) {
                s_tab_r[s_tab_n] = (EpdRect){ x, TAB2_Y, w, TAB_H };
                s_tab_v[s_tab_n++] = sel;
                x += w + gap;
                sel_shown = true;
            }
        }
        if (sel_shown && v == sel) continue;
        const int w = tab_w(v);
        const int limit = overflow ? right - more_w - gap : right;
        if (x + w > limit) break;
        s_tab_r[s_tab_n] = (EpdRect){ x, TAB2_Y, w, TAB_H };
        s_tab_v[s_tab_n++] = v;
        x += w + gap;
    }
    if (overflow) {
        s_tab_r[s_tab_n] = (EpdRect){ x, TAB2_Y, more_w, TAB_H };
        s_tab_v[s_tab_n++] = TAB_MORE;
    }
}

static void draw_tabs(uint8_t* fb) {
    layout_tabs();
    const int sel = ajie_shelves_filter();
    for (int i = 0; i < s_tab_n; i++) {
        char l[AJ_SHELF_NAME_MAX];
        filter_label(s_tab_v[i], l, sizeof(l));
        EpdRect r = s_tab_r[i];
        const bool on = s_tab_v[i] == sel;
        if (on) aj_fill(fb, r, AJ_INK);
        else { aj_fill(fb, r, AJ_INK); aj_fill(fb, (EpdRect){ r.x + 3, r.y + 3, r.width - 6, r.height - 6 }, AJ_WHITE); }
        aj_text_fit_t(fb, r.x + 18, r.y + (r.height - AJ_PX_SMALL) / 2 - 3, r.width - 30, AJ_PX_SMALL, l, on, on ? 15 : AJ_T_INK, on ? 0 : 15);
    }
}

/* ---- 浮层 / Overlays ---- */

static EpdRect card_at(int y, int h) { return (EpdRect){ AJ_MARGIN, y, DLG_W, h }; }

static void card_bg(uint8_t* fb, EpdRect d) {
    aj_fill(fb, (EpdRect){ d.x - 12, d.y - 12, d.width + 24, d.height + 24 }, AJ_WHITE);
    aj_card(fb, d);
}

#define MENU_Y 300
#define MENU_H 590
#define MENU5_H 694  // 书菜单多一行“导出笔记” / The book menu has one extra row, "Export notes"
static EpdRect menu_btn(int i) { return (EpdRect){ AJ_MARGIN + 32, MENU_Y + 150 + i * 104, DLG_W - 64, 88 }; }

#define DEL_H 420
#define DEL_Y ((AJ_H - DEL_H) / 2)
static EpdRect del_btn(int i) {
    const int w = (DLG_W - 3 * 32) / 2;
    return (EpdRect){ AJ_MARGIN + 32 + i * (w + 32), DEL_Y + DEL_H - 32 - 96, w, 88 };
}

#define LIST_Y 190
#define LIST_ROW 84
#define LIST_ROWS 9
#define LIST_H (AJ_H - LIST_Y - 60)
static EpdRect list_row(int k) { return (EpdRect){ AJ_MARGIN + 24, LIST_Y + 110 + k * LIST_ROW, DLG_W - 48, LIST_ROW }; }
static EpdRect list_nav(int i) {
    const int w = (DLG_W - 3 * 24) / 2;
    return (EpdRect){ AJ_MARGIN + 24 + i * (w + 24), LIST_Y + LIST_H - 24 - 80, w, 80 };
}

// 列表项：O_PICK = 各分类 + 清除 + 新建；O_FILTER = 全部 + 各分类 + 未分类。返回总数，v 回填第 k 项的值。
// List entries: O_PICK = categories + clear + new; O_FILTER = all + categories + uncategorized.
#define ITEM_CLEAR (-4)
#define ITEM_NEW (-5)
static int list_items(int k, int* v) {
    const int nc = ajie_shelves_count();
    const int total = nc + 2;
    if (v && k >= 0 && k < total) {
        if (s_ov == O_PICK) *v = k < nc ? k : k == nc ? ITEM_CLEAR : ITEM_NEW;
        else *v = k == 0 ? AJ_SHELF_ALL : k <= nc ? k - 1 : AJ_SHELF_NONE;
    }
    return total;
}

static void draw_list(uint8_t* fb) {
    EpdRect d = card_at(LIST_Y, LIST_H);
    card_bg(fb, d);
    if (s_ov == O_PICK && s_target < 0) {
        char t[48];
        snprintf(t, sizeof(t), aj_tr("移入分类（%d 本）"), s_selc);
        aj_text_t(fb, d.x + 32, d.y + 36, AJ_PX_H2, t, true, AJ_T_INK, 15);
    } else aj_text_t(fb, d.x + 32, d.y + 36, AJ_PX_H2, s_ov == O_PICK ? "设置分类" : "选择分类", true, AJ_T_INK, 15);
    const int total = list_items(0, NULL);
    const int pagesn = (total + LIST_ROWS - 1) / LIST_ROWS;
    if (s_list_page >= pagesn) s_list_page = pagesn - 1;
    const aj_book_t* b = s_ov == O_PICK && s_target >= 0 ? ajie_library_at(s_target) : NULL;
    const int cur = s_ov == O_PICK ? (b ? ajie_shelves_of(b) : -3) : ajie_shelves_filter();
    const bool tagged = b && ajie_shelves_has_tag(b);
    for (int k = 0; k < LIST_ROWS; k++) {
        const int idx = s_list_page * LIST_ROWS + k;
        int v;
        if (idx >= total) break;
        list_items(idx, &v);
        EpdRect r = list_row(k);
        char l[AJ_SHELF_NAME_MAX + 16];
        const bool batch_pick = s_ov == O_PICK && s_target < 0;  // 多选移入：没有“当前分类”可标 / batch move: no current category to mark
        if (v == ITEM_CLEAR) snprintf(l, sizeof(l), "%s", batch_pick || tagged ? "清除手动分类" : cur >= 0 ? "跟随文件夹" : "不分类");
        else if (v == ITEM_NEW) snprintf(l, sizeof(l), "+ 新建分类");
        else filter_label(v, l, sizeof(l));
        const bool on = batch_pick ? false : s_ov == O_FILTER ? v == cur : (v >= 0 && v == cur && tagged) || (v == ITEM_CLEAR && !tagged);
        // 选中：左侧实心方块。/ Selected: a solid square on the left.
        if (on) aj_fill(fb, (EpdRect){ r.x, r.y + LIST_ROW / 2 - 14, 28, 28 }, AJ_INK);
        else if (v != ITEM_NEW) {
            aj_fill(fb, (EpdRect){ r.x, r.y + LIST_ROW / 2 - 14, 28, 28 }, AJ_INK);
            aj_fill(fb, (EpdRect){ r.x + 4, r.y + LIST_ROW / 2 - 10, 20, 20 }, AJ_WHITE);
        }
        aj_text_fit_t(fb, r.x + 50, r.y + (LIST_ROW - AJ_PX_BODY) / 2 - 4, r.width - 60, AJ_PX_BODY, l, on || v == ITEM_NEW, AJ_T_INK, 15);
        if (v >= 0 && ajie_shelves_is_folder(v)) aj_text_right_t(fb, r.x + r.width, r.y + (LIST_ROW - AJ_PX_TINY) / 2 - 2, AJ_PX_TINY, "文件夹", false, AJ_T_INK, 15);
        aj_hline(fb, r.x, r.y + LIST_ROW - 1, r.width, AJ_INK);
    }
    if (pagesn > 1) {
        if (s_list_page > 0) aj_button(fb, list_nav(0), "上一页", false);
        if (s_list_page + 1 < pagesn) aj_button(fb, list_nav(1), "下一页", false);
    } else aj_button(fb, list_nav(1), "关闭", false);
}

static void fmt_size(uint32_t s, char* out, size_t cap) {
    if (s >= 1048576) snprintf(out, cap, "%.1f MB", s / 1048576.0);
    else snprintf(out, cap, "%u KB", (unsigned)((s + 1023) / 1024));
}

static EpdRect s_det_author, s_det_series;  // 详情里作者/系列行的位置，点一下就按它筛选 / Detail rows for author/series; a tap filters by it
static int detail_line(uint8_t* fb, int x, int y, int w, const char* k, const char* v) {
    aj_text_t(fb, x, y, AJ_PX_TINY, k, true, AJ_T_INK, 15);
    return aj_text_wrap_t(fb, x + 120, y - 4, w - 120, AJ_PX_BODY, AJ_PX_BODY + 8, v, 2, false, AJ_T_INK, 15) + 14;
}

static void draw_detail(uint8_t* fb, const aj_book_t* b) {
    EpdRect d = card_at(240, 760);
    card_bg(fb, d);
    const int x = d.x + 32, w = d.width - 64;
    int y = aj_text_wrap_t(fb, x, d.y + 36, w, AJ_PX_H2, AJ_PX_H2 + 10, b->title, 2, true, AJ_T_INK, 15) + 20;
    aj_fill(fb, (EpdRect){ x, y, w, 4 }, AJ_INK);
    y += 30;
    char v[160], sz[24];
    const int y_author = y;
    y = detail_line(fb, x, y, w, "作者", b->author[0] ? b->author : "未知");
    s_det_author = b->author[0] ? (EpdRect){ x, y_author - 8, w, y - y_author + 4 } : (EpdRect){0};
    s_det_series = (EpdRect){0};
    if (b->series[0]) {
        const int y_series = y;
        y = detail_line(fb, x, y, w, "系列", b->series);
        s_det_series = (EpdRect){ x, y_series - 8, w, y - y_series + 4 };
    }
    if (b->publisher[0]) y = detail_line(fb, x, y, w, "出版社", b->publisher);
    int c = ajie_shelves_of(b);
    char cat[AJ_SHELF_NAME_MAX] = "未分类";
    if (c >= 0) ajie_shelves_name(c, cat, sizeof(cat));
    snprintf(v, sizeof(v), "%s%s", cat, c >= 0 && !ajie_shelves_has_tag(b) ? "（文件夹）" : "");
    y = detail_line(fb, x, y, w, "分类", v);
    fmt_size(b->size, sz, sizeof(sz));
    snprintf(v, sizeof(v), "%s · %s", book_format_label((book_format_t)b->fmt)[0] ? book_format_label((book_format_t)b->fmt) : "TXT", sz);
    y = detail_line(fb, x, y, w, "文件", v);
    snprintf(v, sizeof(v), b->has_progress ? "已读 %d%%" : "还没读", b->pct);
    y = detail_line(fb, x, y, w, "进度", v);
    if (b->recent > 1600000000u) {
        int yy, mm, dd;
        ajie_civil_from_days((int)((b->recent + (int64_t)ajie_prefs_tz_offset_min() * 60) / 86400), &yy, &mm, &dd);
        snprintf(v, sizeof(v), "%d年%d月%d日", yy, mm, dd);
        y = detail_line(fb, x, y, w, "上次阅读", v);
    }
    y = detail_line(fb, x, y, w, "位置", b->path);
    aj_button(fb, (EpdRect){ x, d.y + d.height - 32 - 88, w, 88 }, "好", true);
}

/* ---- 整理菜单与分类管理 / Organize menu and category manager ---- */

#define CM_ROWS 8
static int s_cm_page;
static EpdRect cm_btn(int k, int b) {
    const EpdRect r = list_row(k);
    return (EpdRect){ r.x + r.width - 264 + b * 68, r.y + 12, 60, 60 };
}
static EpdRect cm_page_btn(int i) {
    const EpdRect d = card_at(LIST_Y, LIST_H);
    return (EpdRect){ d.x + d.width - 150 + i * 72, d.y + 24, 64, 56 };
}
static int cm_pages(void) {
    const int n = ajie_shelves_count();
    return n > CM_ROWS ? (n + CM_ROWS - 1) / CM_ROWS : 1;
}

static void draw_catmgr(uint8_t* fb) {
    EpdRect d = card_at(LIST_Y, LIST_H);
    card_bg(fb, d);
    aj_text_t(fb, d.x + 32, d.y + 36, AJ_PX_H2, "管理分类", true, AJ_T_INK, 15);
    const int nc = ajie_shelves_count();
    const int pgs = cm_pages();
    if (s_cm_page >= pgs) s_cm_page = pgs - 1;
    if (pgs > 1) {
        chip(fb, cm_page_btn(0), "<", false);
        chip(fb, cm_page_btn(1), ">", false);
    }
    aj_text_fit_t(fb, d.x + 32, d.y + 84, d.width - 64, AJ_PX_TINY, "上 / 下调顺序 · 改 = 改名 · 删 = 删除（文件夹分类只能改名）", false, AJ_T_INK, 15);
    if (nc == 0) {
        aj_text_center_t(fb, d.x + d.width / 2, d.y + 300, AJ_PX_BODY, "还没有分类", true, AJ_T_INK, 15);
        aj_text_center_t(fb, d.x + d.width / 2, d.y + 360, AJ_PX_SMALL, "点下面的「新建分类」，或把书放进文件夹", false, AJ_T_INK, 15);
    }
    for (int k = 0; k < CM_ROWS; k++) {
        const int i = s_cm_page * CM_ROWS + k;
        if (i >= nc) break;
        const EpdRect r = list_row(k);
        char l[AJ_SHELF_NAME_MAX + 8];
        filter_label(i, l, sizeof(l));
        aj_text_fit_t(fb, r.x + 10, r.y + (LIST_ROW - AJ_PX_BODY) / 2 - 14, r.width - 290, AJ_PX_BODY, l, true, AJ_T_INK, 15);
        char sub[48];
        snprintf(sub, sizeof(sub), "%s", ajie_shelves_is_folder(i) ? aj_tr("文件夹") : aj_tr("手动"));
        aj_text_t(fb, r.x + 10, r.y + LIST_ROW / 2 + 8, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
        static const char* const lb[4] = { "上", "下", "改", "删" };
        for (int b = 0; b < 4; b++) {
            const bool off = (b == 0 && i == 0) || (b == 1 && i + 1 >= nc);
            chip(fb, cm_btn(k, b), lb[b], false);
            if (off) aj_fill(fb, (EpdRect){ cm_btn(k, b).x + 6, cm_btn(k, b).y + 6, cm_btn(k, b).width - 12, cm_btn(k, b).height - 12 }, AJ_WHITE);
        }
        aj_hline(fb, r.x, r.y + LIST_ROW - 1, r.width, AJ_INK);
    }
    aj_button(fb, list_nav(0), "新建分类", false);
    aj_button(fb, list_nav(1), "完成", true);
}

static void draw_catdel(uint8_t* fb) {
    char nm[AJ_SHELF_NAME_MAX] = "";
    ajie_shelves_name(s_cat_sel, nm, sizeof(nm));
    EpdRect d = card_at(DEL_Y, DEL_H);
    card_bg(fb, d);
    aj_round_stroke(fb, d, aj_style() == 0 ? 0 : 8, 3, AJ_INK);
    aj_text_t(fb, d.x + 32, d.y + 40, AJ_PX_H2, "删除这个分类？", true, AJ_T_INK, 15);
    aj_text_wrap_t(fb, d.x + 32, d.y + 110, d.width - 64, AJ_PX_BODY, AJ_PX_BODY + 12, nm, 2, true, AJ_T_INK, 15);
    aj_text_t(fb, d.x + 32, d.y + 206, AJ_PX_SMALL, "书不会删除，只是回到原来的文件夹或未分类", false, AJ_T_INK, 15);
    aj_button(fb, del_btn(0), "取消", false);
    aj_button(fb, del_btn(1), "删除", true);
}

static void draw_overlay(uint8_t* fb) {
    const aj_book_t* b = ajie_library_at(s_target);
    switch (s_ov) {
        case O_MENU: {
            if (!b) { s_ov = O_NONE; return; }
            EpdRect d = card_at(MENU_Y, MENU5_H);
            card_bg(fb, d);
            aj_text_wrap_t(fb, d.x + 32, d.y + 36, d.width - 64, AJ_PX_H2, AJ_PX_H2 + 10, b->title, 2, true, AJ_T_INK, 15);
            static const char* const labels[5] = { "设置分类", "删除", "详情", "导出笔记", "取消" };
            for (int i = 0; i < 5; i++) aj_button(fb, menu_btn(i), labels[i], i == 0);
            break;
        }
        case O_DELETE: {
            if (!b) { s_ov = O_NONE; return; }
            // 删除确认卡：白底黑框盖在书架上。/ Delete confirmation: a white framed card over the shelf.
            EpdRect d = card_at(DEL_Y, DEL_H);
            card_bg(fb, d);
            aj_round_stroke(fb, d, aj_style() == 0 ? 0 : 8, 3, AJ_INK);
            aj_text_t(fb, d.x + 32, d.y + 40, AJ_PX_H2, "删除这本书？", true, AJ_T_INK, 15);
            aj_text_wrap_t(fb, d.x + 32, d.y + 110, d.width - 64, AJ_PX_BODY, AJ_PX_BODY + 12, b->title, 2, true, AJ_T_INK, 15);
            aj_text_t(fb, d.x + 32, d.y + 206, AJ_PX_SMALL, "书文件、阅读进度和封面都会删掉，不能恢复", false, AJ_T_INK, 15);
            aj_button(fb, del_btn(0), "取消", false);
            aj_button(fb, del_btn(1), "删除", true);
            break;
        }
        case O_DETAIL: if (b) draw_detail(fb, b); else s_ov = O_NONE; break;
        case O_PICK: case O_FILTER: draw_list(fb); break;
        case O_ORG: {
            EpdRect d = card_at(MENU_Y, MENU_H);
            card_bg(fb, d);
            aj_text_t(fb, d.x + 32, d.y + 36, AJ_PX_H2, "整理书架", true, AJ_T_INK, 15);
            char gl[48];
            snprintf(gl, sizeof(gl), aj_tr("分组：%s"), s_gmode == G_AUTHOR ? aj_tr("作者") : s_gmode == G_SERIES ? aj_tr("系列") : aj_tr("无"));
            const char* const labels[4] = { "多选整理（批量改分类）", "管理分类（排序、改名、删除）", gl, "取消" };
            for (int i = 0; i < 4; i++) aj_button(fb, menu_btn(i), labels[i], i == 0);
            aj_text_fit_t(fb, d.x + 32, d.y + 100, d.width - 64, AJ_PX_TINY, "分组：把同一作者或同一系列的书放在一起看", false, AJ_T_INK, 15);
            break;
        }
        case O_CATMGR: draw_catmgr(fb); break;
        case O_CATDEL: draw_catdel(fb); break;
        default: break;
    }
}

// “正在读”角标：最近读的那本，读过且没读完。/ "Reading" badge: the last-read book when started and unfinished.
static bool is_current(const aj_book_t* b) {
    const aj_book_t* last = ajie_library_last();
    return b && last == b && b->has_progress && b->pct > 0 && b->pct < 99;
}

static void draw_badge(uint8_t* fb, int x, int y) {
    aj_fill(fb, (EpdRect){ x, y, 80, 30 }, AJ_INK);
    int px = AJ_PX_TINY;
    while (px > 16 && aj_text_w(px, "正在读", true) > 72) px -= 2;
    aj_text_center_t(fb, x + 40, y + 2, px, "正在读", true, 15, 0);
}

static void draw_progress_line(uint8_t* fb, const aj_book_t* b, int x, int y, int w) {
    char t[24];
    if (b->has_progress && b->pct > 0) snprintf(t, sizeof(t), aj_tr("已读 %d%%"), b->pct);
    else snprintf(t, sizeof(t), "未读");
    aj_text_t(fb, x, y, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    aj_progress(fb, (EpdRect){ x, y + AJ_PX_TINY + 8, w, 12 }, b->has_progress ? b->pct : 0, AJ_LINE);
}

static void draw_empty(uint8_t* fb) {
    const int y = top_y() + 80;
    if (ajie_library_count() == 0) {
        aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_H2, "书架还是空的", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, y + 60, AJ_PX_SMALL, "打开「传书」，用手机把书放上来", false, AJ_T_INK, 15);
    } else if (in_group()) {
        aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_H2, "没有可分组的书", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, y + 60, AJ_PX_SMALL, s_gmode == G_SERIES ? "书里没有系列信息时会归入「（无系列）」" : "点视图键换回封面", false, AJ_T_INK, 15);
    } else if (s_query[0]) {
        char t[80];
        snprintf(t, sizeof(t), aj_tr("没有找到「%s」"), s_query);
        aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_H2, t, true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, y + 60, AJ_PX_SMALL, "可以用书名全拼或拼音首字母搜", false, AJ_T_INK, 15);
    } else if (s_stat == ST_READING || s_stat == ST_DONE || s_stat == ST_RECENT) {
        aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_H2, s_stat == ST_DONE ? "还没有读完的书" : s_stat == ST_READING ? "还没有在读的书" : "还没有读过的书", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, y + 60, AJ_PX_SMALL, "点「全部」看所有书", false, AJ_T_INK, 15);
    } else {
        aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_H2, "这个分类还没有书", true, AJ_T_INK, 15);
        aj_text_center_t(fb, AJ_W / 2, y + 60, AJ_PX_SMALL, "长按书，选「设置分类」放进来", false, AJ_T_INK, 15);
    }
}

// 多选方框：选中 = 实心黑块里一个白点，没选 = 白底黑框。/ Selection box: selected = solid black with a white dot, else a white box with a black frame.
static void draw_checkbox(uint8_t* fb, int x, int y, bool on) {
    aj_fill(fb, (EpdRect){ x - 3, y - 3, 46, 46 }, AJ_WHITE);
    aj_fill(fb, (EpdRect){ x, y, 40, 40 }, AJ_INK);
    if (on) aj_fill(fb, (EpdRect){ x + 12, y + 12, 16, 16 }, AJ_WHITE);
    else aj_fill(fb, (EpdRect){ x + 4, y + 4, 32, 32 }, AJ_WHITE);
}

static bool selected(int lib_idx) { return s_sel && lib_idx >= 0 && lib_idx < AJ_LIBRARY_MAX && s_sel[lib_idx]; }

static void draw_list_row(uint8_t* fb, int slot, int idx, const aj_book_t* b) {
    const EpdRect r = cell_cover(slot);
    const int right = r.x + r.width;
    int x = r.x;
    if (s_batch) { draw_checkbox(fb, r.x + 2, r.y + (r.height - 40) / 2, selected(idx)); x += 56; }
    if (is_current(b)) { draw_badge(fb, x, r.y + 14); x += 92; }
    const int rw = 150;  // 右侧进度块 / Right progress block
    aj_text_fit_t(fb, x, r.y + 10, right - rw - 16 - x, AJ_PX_BODY, b->title, true, AJ_T_INK, 15);
    char sub[120], sz[24];
    if (b->size >= 1048576) snprintf(sz, sizeof(sz), "%.1f MB", b->size / 1048576.0);
    else snprintf(sz, sizeof(sz), "%u KB", (unsigned)((b->size + 1023) / 1024));
    snprintf(sub, sizeof(sub), "%s%s%s", b->author[0] ? b->author : "", b->author[0] ? " · " : "", sz);
    aj_text_fit_t(fb, r.x + (s_batch ? 56 : 0), r.y + 56, right - rw - 16 - r.x - (s_batch ? 56 : 0), AJ_PX_TINY, sub, false, AJ_T_INK, 15);
    draw_progress_line(fb, b, right - rw, r.y + 20, rw);
    aj_hline(fb, r.x, r.y + r.height - 1, r.width, AJ_INK);
}

// 分组列表的一行：名字、几本几本读完、平均进度。/ One row of the group list: name, counts, average progress.
static void draw_group_row(uint8_t* fb, int slot, int gi) {
    const EpdRect r = cell_cover(slot);
    const grp_t* g = &s_grp[gi];
    const int right = r.x + r.width, rw = 150;
    aj_text_fit_t(fb, r.x, r.y + 10, right - rw - 56, AJ_PX_BODY, g->name, true, AJ_T_INK, 15);
    char sub[64];
    snprintf(sub, sizeof(sub), aj_tr("%d 本 · 读完 %d"), g->count, g->done);
    aj_text_fit_t(fb, r.x, r.y + 56, right - rw - 56, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
    const int avg = g->count ? (int)(g->pct_sum / g->count) : 0;
    char t[24];
    snprintf(t, sizeof(t), aj_tr("平均 %d%%"), avg);
    aj_text_t(fb, right - rw - 30, r.y + 20, AJ_PX_TINY, t, false, AJ_T_INK, 15);
    aj_progress(fb, (EpdRect){ right - rw - 30, r.y + 20 + AJ_PX_TINY + 8, rw - 6, 12 }, avg, AJ_LINE);
    aj_icon(fb, right - 36, r.y + (r.height - 40) / 2, AJ_ICON_CHEVRON, 40, AJ_INK, AJ_WHITE);
    aj_hline(fb, r.x, r.y + r.height - 1, r.width, AJ_INK);
}

// 点开分组后的返回条。/ The back bar shown inside an opened group.
static EpdRect group_bar_rect(void) { return (EpdRect){ AJ_MARGIN, TAB_Y, AJ_W - 2 * AJ_MARGIN, 48 }; }
static void draw_group_bar(uint8_t* fb) {
    const EpdRect r = group_bar_rect();
    aj_fill(fb, r, AJ_INK);
    char t[96];
    snprintf(t, sizeof(t), "< %s：%s · %d 本", s_gmode == G_AUTHOR ? aj_tr("作者") : aj_tr("系列"), s_gname, s_mapn);
    aj_text_fit_t(fb, r.x + 18, r.y + (r.height - AJ_PX_SMALL) / 2 - 3, r.width - 36, AJ_PX_SMALL, t, true, 15, 0);
}

// 一格书（封面 / 书架视图）。返回 false 表示这一格没有书。/ One book cell (cover / shelf view); false when the slot has no book.
static bool draw_cell(uint8_t* fb, int slot) {
    const int idx = lib_index(s_page * per_page() + slot);
    const aj_book_t* b = ajie_library_at(idx);
    if (!b) return false;
    if (list_like()) { draw_list_row(fb, slot, idx, b); return true; }
    EpdRect c = cell_cover(slot);
    // 书脊一侧的投影。/ Shadow on the spine side.
    aj_fill(fb, (EpdRect){ c.x + c.width, c.y + 6, 5, c.height - 6 }, AJ_LINE);
    if (ajie_draw_cover(fb, c, idx) == AJ_COVER_PENDING) s_pending = true;
    if (s_view == VIEW_COVER) {
        if (is_current(b)) draw_badge(fb, c.x, c.y);
        const int ty = c.y + c.height + PLANK_H + 12;
        aj_text_fit_t(fb, c.x, ty, c.width + 8, AJ_PX_SMALL - 2, b->title, true, AJ_T_INK, 15);
        draw_progress_line(fb, b, c.x, ty + 36, c.width);
    } else {
        if (b->has_progress && b->pct > 0) {
            // 读过的书：书顶一条黑色书签。/ Started books get a black ribbon at the top.
            aj_fill(fb, (EpdRect){ c.x + c.width - 26, c.y - 2, 14, 30 }, AJ_INK);
        }
        aj_text_fit_t(fb, c.x, c.y + c.height + PLANK_H + 16, c.width + 8, AJ_PX_TINY - 2, b->title, false, AJ_T_INK, 15);
    }
    if (s_batch) draw_checkbox(fb, c.x + c.width - 46, c.y + 6, selected(idx));  // 右上角，避开“正在读”角标 / top right, clear of the Reading badge
    return true;
}

static void shelf_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    s_pending = false;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_text_t(fb, AJ_MARGIN, AJ_STATUS_H + 24, AJ_PX_H1, "书架", true, AJ_T_INK, 15);
    if (s_scanned && ajie_library_count()) {
        draw_subtitle(fb);
        draw_chips(fb);
        if (in_group() && s_gopen >= 0) { draw_group_bar(fb); s_tab_n = 0; }
        else draw_tabs(fb);
    } else s_tab_n = 0;
    if (!list_like()) {
        // 空书架也画出隔板，像一个真柜子。/ Draw the planks even when empty, like a real cabinet.
        draw_cabinet(fb);
        for (int r = 0; r < rows(); r++) draw_plank(fb, plank_y(r));
    }
    if (!s_scanned) return;
    if (ajie_library_count() == 0 || item_count() == 0) {
        draw_empty(fb);
    } else {
        if (s_page >= pages()) s_page = pages() - 1;
        if (!list_like()) display_note_image_page(s_view == VIEW_COVER ? 370 : 250);  // 封面墙占屏比例 / cover wall share of the screen
        for (int slot = 0; slot < per_page(); slot++) {
            if (group_list()) {
                const int gi = s_page * per_page() + slot;
                if (gi >= s_ngrp) break;
                draw_group_row(fb, slot, gi);
                continue;
            }
            if (!draw_cell(fb, slot)) break;
        }
    }
    aj_dots(fb, AJ_W / 2, AJ_H - 26, 3, 2);  // 小组件 · 首页 · 书架 / widgets · home · shelf
    draw_overlay(fb);
    ajie_toast_draw(fb, s_toast);
}

static void scan(void) {
    read_pico_sd_info_t info = {0};
    if (read_pico_sd_get_info(&info) == ESP_ERR_NOT_FINISHED) return;
    ajie_library_scan();
    ajie_shelves_refresh();
    rebuild();
    s_scanned = true;
}

static void shelf_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_scanned = false;
    s_ov = s_return_mgr ? O_CATMGR : O_NONE;
    s_return_mgr = false;
    s_target = -1;
    if (!s_batch_keep) { s_batch = false; clear_selection(); }
    s_batch_keep = false;
    s_view = ajie_prefs_shelf_view();
    if (!ajie_toast_take(s_toast, sizeof(s_toast))) s_toast[0] = 0;
    scan();
}

static void shelf_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t turn(int dir) {
    int next = s_page + dir;
    if (next < 0 || next >= pages()) return APP_REDRAW_NONE;
    s_page = next;
    return APP_REDRAW_PAGE;
}

static int slot_at(int x, int y) {
    if (group_list()) return -1;
    for (int slot = 0; slot < per_page(); slot++) {
        EpdRect c = cell_cover(slot);
        if (!list_like()) c.height += PLANK_H + (s_view == VIEW_COVER ? 100 : 50);
        if (ui_rect_hit(c, x, y)) return lib_index(s_page * per_page() + slot) >= 0 ? slot : -1;
    }
    return -1;
}

static void set_filter(int v) {
    ajie_shelves_set_filter(v);
    rebuild();
    s_page = 0;
}

static app_redraw_t delete_gesture(const ui_gesture_event_t* ev) {
    if (ui_rect_hit(del_btn(1), ev->x0, ev->y0)) {
        const aj_book_t* b = ajie_library_at(s_target);
        char title[64];
        snprintf(title, sizeof(title), "%.40s", b ? b->title : "");
        esp_err_t err = ajie_library_delete(s_target);
        s_ov = O_NONE;
        s_target = -1;
        if (err == ESP_OK) {
            ajie_library_scan();
            ajie_shelves_refresh();
            rebuild();
            if (s_page >= pages()) s_page = pages() - 1;
            snprintf(s_toast, sizeof(s_toast), aj_tr("已删除《%s》"), title);
        } else snprintf(s_toast, sizeof(s_toast), "删除失败（%s），请重试", esp_err_to_name(err));
        return APP_REDRAW_CLEAN;
    }
    if (ui_rect_hit(del_btn(0), ev->x0, ev->y0) || !ui_rect_hit(card_at(DEL_Y, DEL_H), ev->x0, ev->y0)) {
        s_ov = O_NONE;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

// 把选中的书（按书库序号）收进数组，返回本数。/ Gather the selected books (library indices); returns the count.
static int collect_selection(int* out) {
    int n = 0;
    const int total = ajie_library_count();
    for (int i = 0; i < total && i < AJ_LIBRARY_MAX; i++) if (selected(i)) out[n++] = i;
    return n;
}

static app_redraw_t list_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const uint16_t x = ev->x0, y = ev->y0;
    const int total = list_items(0, NULL), pagesn = (total + LIST_ROWS - 1) / LIST_ROWS;
    if (!ui_rect_hit(card_at(LIST_Y, LIST_H), x, y)) { s_ov = O_NONE; return APP_REDRAW_PAGE; }
    if (pagesn > 1 && s_list_page > 0 && ui_rect_hit(list_nav(0), x, y)) { s_list_page--; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(list_nav(1), x, y)) {
        if (pagesn <= 1) { s_ov = O_NONE; return APP_REDRAW_PAGE; }
        if (s_list_page + 1 < pagesn) { s_list_page++; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    for (int k = 0; k < LIST_ROWS; k++) {
        const int idx = s_list_page * LIST_ROWS + k;
        int v;
        if (idx >= total || !ui_rect_hit(list_row(k), x, y)) continue;
        list_items(idx, &v);
        if (s_ov == O_FILTER) { set_filter(v); s_ov = O_NONE; return APP_REDRAW_PAGE; }
        if (v == ITEM_NEW) {  // 新建分类：共用输入页（可输中文拼音）。/ New category via the shared input page (pinyin input).
            s_ov = O_NONE;
            s_cat_new_only = false;
            s_batch_keep = s_batch;
            ajie_textinput_open(ctx, "新建分类", "分类名", "", 12, 31, false, shelf_newcat_done);
            return APP_REDRAW_NONE;
        }
        if (s_batch && s_target < 0) {  // 多选：整批移入 / Multi-select: move the whole batch
            int* arr = heap_caps_malloc(sizeof(int) * AJ_LIBRARY_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            const int n = arr ? collect_selection(arr) : 0;
            char cn[AJ_SHELF_NAME_MAX] = "";
            if (v >= 0) ajie_shelves_name(v, cn, sizeof(cn));
            if (n > 0 && ajie_shelves_set_many(arr, n, v == ITEM_CLEAR ? -1 : v) == ESP_OK) {
                if (v >= 0) snprintf(s_toast, sizeof(s_toast), aj_tr("已把 %d 本放进「%s」"), n, cn);
                else snprintf(s_toast, sizeof(s_toast), aj_tr("已清除 %d 本的手动分类"), n);
            } else snprintf(s_toast, sizeof(s_toast), "保存失败，请检查存储卡");
            free(arr);
            s_batch = false;
            clear_selection();
            ajie_shelves_refresh();
            rebuild();
            if (s_page >= pages()) s_page = pages() - 1;
            s_ov = O_NONE;
            return APP_REDRAW_PAGE;
        }
        const aj_book_t* b = ajie_library_at(s_target);
        esp_err_t err = ajie_shelves_set(b, v == ITEM_CLEAR ? -1 : v);
        char cat[AJ_SHELF_NAME_MAX] = "";
        if (v >= 0) ajie_shelves_name(v, cat, sizeof(cat));
        if (err != ESP_OK) snprintf(s_toast, sizeof(s_toast), "保存失败，请检查存储卡");
        else if (v >= 0) snprintf(s_toast, sizeof(s_toast), "已放进「%s」", cat);
        else snprintf(s_toast, sizeof(s_toast), "已清除手动分类");
        rebuild();
        if (s_page >= pages()) s_page = pages() - 1;
        s_ov = O_NONE;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

// 输入页回来：应用搜索词。/ Back from the input page: apply the search text.
static void shelf_search_done(const char* text, bool ok) {
    if (!ok || !text) return;
    snprintf(s_query, sizeof(s_query), "%s", text);
    rebuild();
    s_page = 0;
}

// 输入页回来：新建分类并放入当前这本书。/ Back from the input page: create the category and file the current book in it.
static void shelf_newcat_done(const char* text, bool ok) {
    if (!ok || !text || !text[0]) return;
    const bool only = s_cat_new_only;
    s_cat_new_only = false;
    int v = ajie_shelves_add(text);
    char t[96];
    if (v < 0) ajie_toast_set("新建失败，请检查存储卡");
    else if (only) { snprintf(t, sizeof(t), aj_tr("已新建「%s」"), text); ajie_toast_set(t); }
    else if (s_batch && s_target < 0) {  // 多选：整批放进新分类 / Multi-select: the whole batch goes into the new category
        int* arr = heap_caps_malloc(sizeof(int) * AJ_LIBRARY_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        const int n = arr ? collect_selection(arr) : 0;
        if (n > 0 && ajie_shelves_set_many(arr, n, v) == ESP_OK) { snprintf(t, sizeof(t), aj_tr("已把 %d 本放进「%s」"), n, text); ajie_toast_set(t); }
        else ajie_toast_set("保存失败，请检查存储卡");
        free(arr);
        s_batch = false;
        clear_selection();
    } else {
        const aj_book_t* b = ajie_library_at(s_target);
        if (ajie_shelves_set(b, v) != ESP_OK) ajie_toast_set("新建失败，请检查存储卡");
        else { snprintf(t, sizeof(t), aj_tr("已新建「%s」并放入"), text); ajie_toast_set(t); }
    }
    ajie_shelves_refresh();
}

// 输入页回来：给分类改名。/ Back from the input page: rename the category.
static void shelf_rename_done(const char* text, bool ok) {
    if (!ok || !text || !text[0] || s_cat_sel < 0) return;
    if (ajie_shelves_rename(s_cat_sel, text) == ESP_OK) ajie_toast_set("已改名");
    else ajie_toast_set("改名失败，请检查存储卡");
    ajie_shelves_refresh();
}

// 刷新分类管理卡片（局部）。/ Repaint the category manager card (partial refresh).
static app_redraw_t mgr_repaint(app_ctx_t* ctx) {
    draw_catmgr(ctx->fb);
    const EpdRect d = card_at(LIST_Y, LIST_H);
    s_area = (EpdRect){ d.x - 12, d.y - 12, d.width + 24, d.height + 24 };
    return APP_REDRAW_AREA;
}

static app_redraw_t org_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    (void)ctx;
    const uint16_t x = ev->x0, y = ev->y0;
    if (ui_rect_hit(menu_btn(0), x, y)) {  // 多选整理 / multi-select
        if (group_list()) { snprintf(s_toast, sizeof(s_toast), "先点开一个作者或系列，再多选"); s_ov = O_NONE; return APP_REDRAW_PAGE; }
        if (!s_sel) s_sel = heap_caps_calloc(AJ_LIBRARY_MAX, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_sel) { snprintf(s_toast, sizeof(s_toast), "内存不足"); s_ov = O_NONE; return APP_REDRAW_PAGE; }
        clear_selection();
        s_batch = true;
        s_target = -1;
        s_ov = O_NONE;
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(menu_btn(1), x, y)) { s_ov = O_CATMGR; s_cm_page = 0; return APP_REDRAW_PAGE; }
    if (ui_rect_hit(menu_btn(2), x, y)) {  // 分组：无 → 作者 → 系列 / group: none → author → series
        s_gmode = (s_gmode + 1) % 3;
        s_gopen = -1;
        s_gname[0] = 0;
        s_page = 0;
        rebuild();
        s_ov = O_NONE;
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(menu_btn(3), x, y) || !ui_rect_hit(card_at(MENU_Y, MENU_H), x, y)) { s_ov = O_NONE; return APP_REDRAW_PAGE; }
    return APP_REDRAW_NONE;
}

static app_redraw_t catmgr_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const uint16_t x = ev->x0, y = ev->y0;
    const int nc = ajie_shelves_count(), pgs = cm_pages();
    if (!ui_rect_hit(card_at(LIST_Y, LIST_H), x, y)) { s_ov = O_NONE; rebuild(); return APP_REDRAW_PAGE; }
    if (ui_rect_hit(list_nav(1), x, y)) { s_ov = O_NONE; rebuild(); return APP_REDRAW_PAGE; }
    if (ui_rect_hit(list_nav(0), x, y)) {
        s_cat_new_only = true;
        s_return_mgr = true;
        ajie_textinput_open(ctx, "新建分类", "分类名", "", 12, 31, false, shelf_newcat_done);
        return APP_REDRAW_NONE;
    }
    if (pgs > 1) {
        if (ui_rect_hit(cm_page_btn(0), x, y)) { if (s_cm_page > 0) { s_cm_page--; return mgr_repaint(ctx); } return APP_REDRAW_NONE; }
        if (ui_rect_hit(cm_page_btn(1), x, y)) { if (s_cm_page + 1 < pgs) { s_cm_page++; return mgr_repaint(ctx); } return APP_REDRAW_NONE; }
    }
    for (int k = 0; k < CM_ROWS; k++) {
        const int i = s_cm_page * CM_ROWS + k;
        if (i >= nc) break;
        for (int b = 0; b < 4; b++) {
            if (!ui_rect_hit_pad(cm_btn(k, b), x, y)) continue;
            if (b == 0 || b == 1) {
                const int j = i + (b == 0 ? -1 : 1);
                if (j < 0 || j >= nc) return APP_REDRAW_NONE;
                if (ajie_shelves_move(i, b == 0 ? -1 : 1) != ESP_OK) { snprintf(s_toast, sizeof(s_toast), "保存失败，请检查存储卡"); return APP_REDRAW_PAGE; }
                s_cm_page = j / CM_ROWS;
                return mgr_repaint(ctx);
            }
            s_cat_sel = i;
            if (b == 2) {
                char nm[AJ_SHELF_NAME_MAX] = "";
                ajie_shelves_name(i, nm, sizeof(nm));
                s_return_mgr = true;
                ajie_textinput_open(ctx, "改分类名", "新名称", nm, 12, 31, false, shelf_rename_done);
                return APP_REDRAW_NONE;
            }
            if (ajie_shelves_is_folder(i)) { snprintf(s_toast, sizeof(s_toast), "文件夹分类不能删除，只能改名"); return APP_REDRAW_PAGE; }
            s_ov = O_CATDEL;
            return APP_REDRAW_PAGE;
        }
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t catdel_gesture(const ui_gesture_event_t* ev) {
    if (ui_rect_hit(del_btn(1), ev->x0, ev->y0)) {
        const esp_err_t err = ajie_shelves_remove(s_cat_sel);
        if (err == ESP_OK) snprintf(s_toast, sizeof(s_toast), "已删除分类");
        else snprintf(s_toast, sizeof(s_toast), "删除失败（%s）", esp_err_to_name(err));
        ajie_shelves_refresh();
        rebuild();
        s_ov = O_CATMGR;
        return APP_REDRAW_PAGE;
    }
    if (ui_rect_hit(del_btn(0), ev->x0, ev->y0) || !ui_rect_hit(card_at(DEL_Y, DEL_H), ev->x0, ev->y0)) { s_ov = O_CATMGR; return APP_REDRAW_PAGE; }
    return APP_REDRAW_NONE;
}

static app_redraw_t overlay_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const uint16_t x = ev->x0, y = ev->y0;
    switch (s_ov) {
        case O_MENU:
            if (ui_rect_hit(menu_btn(0), x, y)) { s_ov = O_PICK; s_list_page = 0; return APP_REDRAW_PAGE; }
            if (ui_rect_hit(menu_btn(1), x, y)) { s_ov = O_DELETE; return APP_REDRAW_PAGE; }
            if (ui_rect_hit(menu_btn(2), x, y)) { s_ov = O_DETAIL; return APP_REDRAW_PAGE; }
            if (ui_rect_hit(menu_btn(3), x, y)) {  // 导出全部书的笔记（后台）/ Export every book's notes (background)
                if (ajie_notes_job_busy()) snprintf(s_toast, sizeof(s_toast), "%s", aj_tr("正在导出笔记…"));
                else if (ajie_notes_job_start(ajie_prefs_notes_dav() || ajie_prefs_notes_hook()[0]))
                    snprintf(s_toast, sizeof(s_toast), "%s", aj_tr("已开始导出笔记，完成后在卡上 .ajie/notes"));
                else snprintf(s_toast, sizeof(s_toast), "%s", aj_tr("导出失败，稍后再试"));
                s_ov = O_NONE;
                return APP_REDRAW_PAGE;
            }
            if (ui_rect_hit(menu_btn(4), x, y) || !ui_rect_hit(card_at(MENU_Y, MENU5_H), x, y)) { s_ov = O_NONE; return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        case O_DELETE: return delete_gesture(ev);
        case O_DETAIL: {
            // 点作者或系列那一行：按它筛选书架（等同搜索）。/ Tapping the author or series row filters the shelf by it (like a search).
            const aj_book_t* db = s_target >= 0 ? ajie_library_at(s_target) : NULL;
            const char* pick = NULL;
            if (db && s_det_author.width && ui_rect_hit(s_det_author, x, y)) pick = db->author;
            else if (db && s_det_series.width && ui_rect_hit(s_det_series, x, y)) pick = db->series;
            if (pick && pick[0]) {
                size_t qn = strlen(pick);
                if (qn >= sizeof(s_query)) { qn = sizeof(s_query) - 1; while (qn && ((unsigned char)pick[qn] & 0xc0) == 0x80) --qn; }  // 在字符边界截断 / cut on a character boundary
                memcpy(s_query, pick, qn);
                s_query[qn] = 0;
                rebuild();
                s_page = 0;
                s_ov = O_NONE;
                return APP_REDRAW_FULL;
            }
            s_ov = O_NONE;
            return APP_REDRAW_PAGE;
        }
        case O_PICK: case O_FILTER: return list_gesture(ctx, ev);
        case O_ORG: return org_gesture(ctx, ev);
        case O_CATMGR: return catmgr_gesture(ctx, ev);
        case O_CATDEL: return catdel_gesture(ev);
        default: return APP_REDRAW_NONE;
    }
}

// 多选方框的位置。/ Where a slot's checkbox sits.
static void checkbox_pos(int slot, int* x, int* y) {
    const EpdRect c = cell_cover(slot);
    if (list_like()) { *x = c.x + 2; *y = c.y + (c.height - 40) / 2; }
    else { *x = c.x + c.width - 46; *y = c.y + 6; }
}

// 点一本：翻转选中，只重画方框和标题行的计数，局部刷新。/ Toggle one book: repaint only its box and the title-row count.
static app_redraw_t batch_toggle(app_ctx_t* ctx, int slot) {
    const int idx = lib_index(s_page * per_page() + slot);
    if (idx < 0 || !s_sel || idx >= AJ_LIBRARY_MAX) return APP_REDRAW_NONE;
    s_sel[idx] = !s_sel[idx];
    s_selc += s_sel[idx] ? 1 : -1;
    int bx, by;
    checkbox_pos(slot, &bx, &by);
    draw_checkbox(ctx->fb, bx, by, s_sel[idx]);
    const EpdRect head = draw_head_state(ctx->fb);
    const int x0 = head.x < bx - 3 ? head.x : bx - 3, y0 = head.y;
    const int x1 = head.x + head.width > bx + 43 ? head.x + head.width : bx + 43, y1 = by + 43;
    s_area = (EpdRect){ x0, y0, x1 - x0, y1 - y0 };
    return APP_REDRAW_AREA;
}

static EpdRect shelf_area(app_ctx_t* ctx) {
    (void)ctx;
    return s_area;
}

static void set_group_mode(int next_pos) {
    // 视图轮换：封面 → 列表 → 书架 → 作者 → 系列。/ View cycle: cover → list → shelf → author → series.
    if (next_pos < VIEW_COUNT) { s_gmode = G_NONE; s_view = next_pos; ajie_prefs_set_shelf_view(s_view); }
    else s_gmode = next_pos - VIEW_COUNT + 1;
    s_gopen = -1;
    s_gname[0] = 0;
    s_page = 0;
    rebuild();
}

static app_redraw_t shelf_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (s_ov != O_NONE) return overlay_gesture(ctx, ev);
    if (ev->type == UI_GESTURE_LONG_PRESS && s_scanned && !s_batch) {
        int slot = slot_at(ev->x0, ev->y0);
        if (slot < 0) return APP_REDRAW_NONE;
        s_toast[0] = 0;
        s_target = lib_index(s_page * per_page() + slot);
        s_ov = O_MENU;
        return APP_REDRAW_PAGE;
    }
    if (s_toast[0] && ev->type == UI_GESTURE_TAP) { s_toast[0] = 0; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R) {
        if (in_group() && s_gopen >= 0) { s_gopen = -1; s_page = 0; rebuild(); return APP_REDRAW_PAGE; }  // 分组里先退回分组列表 / inside a group, back to the list first
        s_batch = false;
        clear_selection();
        ctx->request_app = &app_ajie_home;
        return APP_REDRAW_NONE;
    }
    if (ev->type == UI_GESTURE_SWIPE_U) return turn(1);
    if (ev->type == UI_GESTURE_SWIPE_D) return turn(-1);
    if (ev->type != UI_GESTURE_TAP || !s_scanned) return APP_REDRAW_NONE;
    const uint16_t x = ev->x0, y = ev->y0;
    if (ajie_library_count() == 0) {
        if (y > top_y() && y < top_y() + 200) ctx->request_app = &app_ajie_transfer;
        return APP_REDRAW_NONE;
    }
    if (s_batch) {  // 多选：取消 / 全选或清空 / 移入 / Multi-select: cancel / all or clear / move
        if (ui_rect_hit_pad(chip_rect(CH_ORG), x, y)) { s_batch = false; clear_selection(); return APP_REDRAW_PAGE; }
        if (ui_rect_hit_pad(chip_rect(CH_SEARCH), x, y)) {
            if (s_selc > 0) clear_selection();
            else if (s_sel) for (int k = 0; k < s_mapn; k++) { s_sel[s_map[k]] = 1; s_selc++; }
            return APP_REDRAW_PAGE;
        }
        if (ui_rect_hit_pad(chip_rect(CH_VIEW), x, y)) {
            if (s_selc <= 0) { snprintf(s_toast, sizeof(s_toast), "先点书选几本"); return APP_REDRAW_PAGE; }
            s_ov = O_PICK;
            s_target = -1;
            s_list_page = 0;
            return APP_REDRAW_PAGE;
        }
    } else {
        if (ui_rect_hit_pad(chip_rect(CH_ORG), x, y)) { s_ov = O_ORG; return APP_REDRAW_PAGE; }
        if (ui_rect_hit_pad(chip_rect(CH_SEARCH), x, y)) {  // 搜索：共用输入页，可输拼音、首字母、汉字。/ Search via the shared input page.
            ajie_textinput_open(ctx, "搜索书名", "书名全拼、首字母或汉字；留空确定 = 取消搜索", s_query, 16, (int)sizeof(s_query) - 1, true, shelf_search_done);
            return APP_REDRAW_NONE;
        }
        if (ui_rect_hit_pad(chip_rect(CH_VIEW), x, y)) {
            const int pos = s_gmode == G_NONE ? s_view : VIEW_COUNT - 1 + s_gmode;
            set_group_mode((pos + 1) % (VIEW_COUNT + 2));
            return APP_REDRAW_PAGE;
        }
    }
    if (in_group() && s_gopen >= 0) {
        if (ui_rect_hit_pad(group_bar_rect(), x, y)) { s_gopen = -1; s_page = 0; rebuild(); return APP_REDRAW_PAGE; }
    } else {
        for (int i = 0; i < ST_COUNT; i++) {
            if (ui_rect_hit_pad(stat_rect(i), x, y)) {
                if (s_stat == i) return APP_REDRAW_NONE;
                s_stat = i;
                rebuild();
                s_page = 0;
                return APP_REDRAW_PAGE;
            }
        }
        if (ui_rect_hit_pad(sort_rect(), x, y)) {  // 排序：按阅读 → 按书名 → 按时间 / Sort: read → title → time
            ajie_prefs_set_sort((aj_sort_t)((ajie_prefs_sort() + 1) % AJ_SORT_COUNT));
            ajie_library_sort();
            rebuild();
            s_page = 0;
            return APP_REDRAW_PAGE;
        }
        for (int i = 0; i < s_tab_n; i++) {
            if (!ui_rect_hit_pad(s_tab_r[i], x, y)) continue;
            if (s_tab_v[i] == TAB_MORE) { s_ov = O_FILTER; s_list_page = 0; return APP_REDRAW_PAGE; }
            if (s_tab_v[i] == ajie_shelves_filter()) return APP_REDRAW_NONE;
            set_filter(s_tab_v[i]);
            return APP_REDRAW_PAGE;
        }
    }
    if (group_list()) {  // 点一组：列出这个作者/系列的书 / Tap a group: list its books
        for (int slot = 0; slot < per_page(); slot++) {
            const int gi = s_page * per_page() + slot;
            if (gi >= s_ngrp) break;
            if (!ui_rect_hit(cell_cover(slot), x, y)) continue;
            snprintf(s_gname, sizeof(s_gname), "%s", s_grp[gi].name);
            s_gopen = gi;
            s_page = 0;
            rebuild();
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    const int slot = slot_at(x, y);
    if (slot < 0) return APP_REDRAW_NONE;
    if (s_batch) return batch_toggle(ctx, slot);
    ajie_open_book_from(ctx, ajie_library_at(lib_index(s_page * per_page() + slot)), cell_cover(slot));
    return APP_REDRAW_NONE;
}

static app_redraw_t shelf_tick(app_ctx_t* ctx) {
    if (ctx->touch && ctx->touch->touched) return APP_REDRAW_NONE;
    if (!s_scanned) {
        scan();
        return s_scanned ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
    }
    if (!s_pending || s_ov != O_NONE) return APP_REDRAW_NONE;
    for (int slot = 0; slot < per_page(); slot++) {
        if (ajie_cover_prepare(lib_index(s_page * per_page() + slot))) return APP_REDRAW_NONE;
    }
    return APP_REDRAW_PAGE;
}

const app_desc_t app_ajie_shelf = {
    .title = "书架 Shelf",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = shelf_enter,
    .on_exit = shelf_exit,
    .render = shelf_render,
    .on_gesture = shelf_gesture,
    .on_tick = shelf_tick,
    .area_hint = shelf_area,
};
