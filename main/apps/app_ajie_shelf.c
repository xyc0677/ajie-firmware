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
#include "ajie_ui.h"
#include "display.h"
#include "app.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "read_pico_search.h"
#include "read_pico_sd.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

#define TAB_Y 146
#define TAB_H 52
#define TAB_MAX 12
#define PLANK_H 16
#define BOTTOM_LIMIT (AJ_H - 56)
#define LIST_ROW_H 104

typedef enum { VIEW_COVER = 0, VIEW_LIST, VIEW_SHELF, VIEW_COUNT } view_t;
typedef enum { ST_RECENT = 0, ST_ALL, ST_READING, ST_DONE, ST_COUNT } status_t;

typedef enum { O_NONE = 0, O_MENU, O_DELETE, O_DETAIL, O_PICK, O_FILTER, O_KB } overlay_t;

static int s_view = VIEW_COVER;
static int s_stat = ST_ALL;
static char s_query[48];      ///< 搜索词（空 = 不搜）/ Search text (empty = none)
static bool s_kb_search;      ///< 屏幕键盘当前是搜索还是新建分类 / On-screen keyboard is for search, not a new category

static int s_page;
static bool s_scanned;
static char s_toast[96];
static bool s_pending;
static overlay_t s_ov;
static int s_target = -1;     ///< 菜单对应的书库序号 / Library index the menu acts on
static int* s_map;            ///< 当前筛选下可见书的书库序号（PSRAM）/ Library indices passing the filter (PSRAM)
static int s_mapn;
static int s_list_page;       ///< 分类列表翻页 / Category list page
static char s_name[AJ_SHELF_ID_MAX];
static bool s_upper;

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

static void rebuild(void) {
    if (!s_map) s_map = heap_caps_malloc(sizeof(int) * AJ_LIBRARY_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_mapn = 0;
    if (!s_map) return;
    const int f = ajie_shelves_filter();
    const int n = ajie_library_count();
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

/* ---- 版面：随视图变化 / Geometry per view ---- */

static bool has_cats(void) { return ajie_shelves_count() > 0; }
#define TAB2_Y (TAB_Y + 60)
// 内容区上沿：状态行之下，有分类时再让出一行。/ Content top: below the status row, one more row when categories exist.
static int top_y(void) { return has_cats() ? 284 : 226; }
static int cols(void) { return s_view == VIEW_COVER ? 3 : s_view == VIEW_SHELF ? 4 : 1; }
static int cw(void) { return s_view == VIEW_COVER ? 192 : 134; }
static int ch(void) { return s_view == VIEW_COVER ? 268 : 188; }
static int row_h(void) {
    if (s_view == VIEW_LIST) return LIST_ROW_H;
    const int nrows = s_view == VIEW_COVER ? 2 : 3;
    const int h = (BOTTOM_LIMIT - top_y()) / nrows;
    const int cap = s_view == VIEW_COVER ? 430 : 318;
    return h > cap ? cap : h;
}
static int rows(void) { return s_view == VIEW_LIST ? (BOTTOM_LIMIT - top_y()) / LIST_ROW_H : s_view == VIEW_COVER ? 2 : 3; }
static int per_page(void) { return cols() * rows(); }
static int pages(void) { return s_mapn ? (s_mapn + per_page() - 1) / per_page() : 1; }
static int gap_x(void) { return cols() > 1 ? (AJ_W - 2 * AJ_MARGIN - cols() * cw()) / (cols() - 1) : 0; }

static int plank_y(int row) { return top_y() + row * row_h() + 22 + ch(); }

static EpdRect cell_cover(int slot) {
    if (s_view == VIEW_LIST) return (EpdRect){ AJ_MARGIN, top_y() + slot * LIST_ROW_H, AJ_W - 2 * AJ_MARGIN, LIST_ROW_H };
    const int row = slot / cols(), col = slot % cols();
    return (EpdRect){ AJ_MARGIN + col * (cw() + gap_x()), plank_y(row) - ch(), cw(), ch() };
}

// 视图 / 搜索 两个小按钮（标题行右侧）。/ View and search chips on the title row.
static EpdRect chip_rect(int i) {
    return (EpdRect){ AJ_W - AJ_MARGIN - (2 - i) * 108 + 12, AJ_STATUS_H + 30, 96, 48 };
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

static void draw_chips(uint8_t* fb) {
    static const char* const view_names[VIEW_COUNT] = { "封面", "列表", "书架" };
    static const char* const stat_names[ST_COUNT] = { "最近", "全部", "在读", "读完" };
    static const char* const sort_names[AJ_SORT_COUNT] = { "按阅读", "按书名", "按时间" };
    chip(fb, chip_rect(0), "搜索", s_query[0] != 0);
    chip(fb, chip_rect(1), view_names[s_view], false);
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
    aj_text_t(fb, d.x + 32, d.y + 36, AJ_PX_H2, s_ov == O_PICK ? "设置分类" : "选择分类", true, AJ_T_INK, 15);
    const int total = list_items(0, NULL);
    const int pagesn = (total + LIST_ROWS - 1) / LIST_ROWS;
    if (s_list_page >= pagesn) s_list_page = pagesn - 1;
    const aj_book_t* b = s_ov == O_PICK ? ajie_library_at(s_target) : NULL;
    const int cur = s_ov == O_PICK ? ajie_shelves_of(b) : ajie_shelves_filter();
    const bool tagged = b && ajie_shelves_has_tag(b);
    for (int k = 0; k < LIST_ROWS; k++) {
        const int idx = s_list_page * LIST_ROWS + k;
        int v;
        if (idx >= total) break;
        list_items(idx, &v);
        EpdRect r = list_row(k);
        char l[AJ_SHELF_NAME_MAX + 16];
        if (v == ITEM_CLEAR) snprintf(l, sizeof(l), "%s", tagged ? "清除手动分类" : cur >= 0 ? "跟随文件夹" : "不分类");
        else if (v == ITEM_NEW) snprintf(l, sizeof(l), "+ 新建分类");
        else filter_label(v, l, sizeof(l));
        const bool on = s_ov == O_FILTER ? v == cur : (v >= 0 && v == cur && tagged) || (v == ITEM_CLEAR && !tagged);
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

/* ---- 屏幕键盘 / On-screen keyboard ---- */

// 写法同同步页的搜索键盘：4 行 10 键 + 大写 / 空格 / 退格 + 取消 / 确定。
// Same as the sync page's search keyboard: 4 rows of 10, shift / space / backspace, cancel / OK.
#define KB_Y 420
#define KB_KH 84
#define KB_GAP 6
#define KB_ROW (KB_KH + 12)

static const char* kb_chars(void) {
    return s_upper ? "1234567890QWERTYUIOPASDFGHJKL-ZXCVBNM_.+" : "1234567890qwertyuiopasdfghjkl-zxcvbnm_.+";
}

static EpdRect kb_rect(int id) {
    const int w = AJ_W - 2 * AJ_MARGIN;
    if (id < 40) {
        const int kw = (w - 9 * KB_GAP) / 10;
        return (EpdRect){ AJ_MARGIN + (id % 10) * (kw + KB_GAP), KB_Y + (id / 10) * KB_ROW, kw, KB_KH };
    }
    const int y4 = KB_Y + 4 * KB_ROW, y5 = y4 + KB_ROW + 24;
    if (id == 40) return (EpdRect){ AJ_MARGIN, y4, 150, KB_KH };
    if (id == 41) return (EpdRect){ AJ_MARGIN + 150 + 12, y4, w - 2 * (150 + 12), KB_KH };
    if (id == 42) return (EpdRect){ AJ_W - AJ_MARGIN - 150, y4, 150, KB_KH };
    const int hw = (w - 24) / 2;
    if (id == 43) return (EpdRect){ AJ_MARGIN, y5, hw, 88 };
    return (EpdRect){ AJ_W - AJ_MARGIN - hw, y5, hw, 88 };
}

static void draw_kb(uint8_t* fb) {
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, s_kb_search ? "搜索书名" : "新建分类", true, NULL);
    const EpdRect field = { AJ_MARGIN, AJ_BODY_TOP + 30, AJ_W - 2 * AJ_MARGIN, 100 };
    aj_card(fb, field);
    int tx = field.x + 24;
    if (s_name[0]) {
        aj_text_t(fb, tx, field.y + 24, AJ_PX_H2, s_name, false, AJ_T_INK, 15);
        tx += aj_text_w(AJ_PX_H2, s_name, false) + 6;
        aj_fill(fb, (EpdRect){ tx, field.y + 24, 16, 44 }, AJ_INK);
    } else aj_text_t(fb, tx, field.y + 30, AJ_PX_SMALL, s_kb_search ? "书名全拼或拼音首字母" : "分类名（英文）", false, AJ_T_INK, 15);
    aj_text_t(fb, AJ_MARGIN, field.y + field.height + 26, AJ_PX_TINY,
              s_kb_search ? "例：「fslj」或「fushengliuji」；清空后点确定取消搜索" : "中文名可在传书网页「设备 · 书架分类」里改", false, AJ_T_INK, 15);
    const char* keys = kb_chars();
    for (int i = 0; i < 40; i++) {
        char label[2] = { keys[i], 0 };
        aj_button(fb, kb_rect(i), label, false);
    }
    aj_button(fb, kb_rect(40), s_upper ? "abc" : "ABC", s_upper);
    aj_button(fb, kb_rect(41), "空格", false);
    aj_button(fb, kb_rect(42), "退格", false);
    aj_button(fb, kb_rect(43), "取消", false);
    aj_button(fb, kb_rect(44), "确定", true);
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

static void draw_overlay(uint8_t* fb) {
    const aj_book_t* b = ajie_library_at(s_target);
    switch (s_ov) {
        case O_MENU: {
            if (!b) { s_ov = O_NONE; return; }
            EpdRect d = card_at(MENU_Y, MENU_H);
            card_bg(fb, d);
            aj_text_wrap_t(fb, d.x + 32, d.y + 36, d.width - 64, AJ_PX_H2, AJ_PX_H2 + 10, b->title, 2, true, AJ_T_INK, 15);
            static const char* const labels[4] = { "设置分类", "删除", "详情", "取消" };
            for (int i = 0; i < 4; i++) aj_button(fb, menu_btn(i), labels[i], i == 0);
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

static void draw_list_row(uint8_t* fb, int slot, int idx, const aj_book_t* b) {
    const EpdRect r = cell_cover(slot);
    const int right = r.x + r.width;
    int x = r.x;
    if (is_current(b)) { draw_badge(fb, x, r.y + 14); x += 92; }
    const int rw = 150;  // 右侧进度块 / Right progress block
    aj_text_fit_t(fb, x, r.y + 10, right - rw - 16 - x, AJ_PX_BODY, b->title, true, AJ_T_INK, 15);
    char sub[120], sz[24];
    if (b->size >= 1048576) snprintf(sz, sizeof(sz), "%.1f MB", b->size / 1048576.0);
    else snprintf(sz, sizeof(sz), "%u KB", (unsigned)((b->size + 1023) / 1024));
    snprintf(sub, sizeof(sub), "%s%s%s", b->author[0] ? b->author : "", b->author[0] ? " · " : "", sz);
    aj_text_fit_t(fb, r.x, r.y + 56, right - rw - 16 - r.x, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
    draw_progress_line(fb, b, right - rw, r.y + 20, rw);
    aj_hline(fb, r.x, r.y + r.height - 1, r.width, AJ_INK);
    (void)idx;
}

static void shelf_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    if (s_ov == O_KB) { draw_kb(fb); return; }
    s_pending = false;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_text_t(fb, AJ_MARGIN, AJ_STATUS_H + 24, AJ_PX_H1, "书架", true, AJ_T_INK, 15);
    if (s_scanned && ajie_library_count()) {
        char sub[96];
        if (s_query[0]) snprintf(sub, sizeof(sub), "搜「%.12s」· %d 本", s_query, s_mapn);
        else snprintf(sub, sizeof(sub), aj_tr("%d 本 · 第 %d/%d 页"), s_mapn, s_page + 1, pages());
        aj_text_t(fb, AJ_MARGIN + aj_text_w(AJ_PX_H1, "书架", true) + 20, AJ_STATUS_H + 50, AJ_PX_TINY, sub, false, AJ_T_INK, 15);
        draw_chips(fb);
        draw_tabs(fb);
    } else s_tab_n = 0;
    if (s_view != VIEW_LIST) {
        // 空书架也画出隔板，像一个真柜子。/ Draw the planks even when empty, like a real cabinet.
        draw_cabinet(fb);
        for (int r = 0; r < rows(); r++) draw_plank(fb, plank_y(r));
    }
    if (!s_scanned) return;
    if (ajie_library_count() == 0 || s_mapn == 0) {
        draw_empty(fb);
    } else {
        if (s_page >= pages()) s_page = pages() - 1;
        if (s_view != VIEW_LIST) display_note_image_page(s_view == VIEW_COVER ? 370 : 250);  // 封面墙占屏比例 / cover wall share of the screen
        for (int slot = 0; slot < per_page(); slot++) {
            const int idx = lib_index(s_page * per_page() + slot);
            const aj_book_t* b = ajie_library_at(idx);
            if (!b) break;
            if (s_view == VIEW_LIST) { draw_list_row(fb, slot, idx, b); continue; }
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
    s_ov = O_NONE;
    s_target = -1;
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
    for (int slot = 0; slot < per_page(); slot++) {
        EpdRect c = cell_cover(slot);
        if (s_view != VIEW_LIST) c.height += PLANK_H + (s_view == VIEW_COVER ? 100 : 50);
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

static app_redraw_t list_gesture(const ui_gesture_event_t* ev) {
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
        if (v == ITEM_NEW) { s_name[0] = 0; s_upper = false; s_kb_search = false; s_ov = O_KB; return APP_REDRAW_FULL; }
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

static app_redraw_t kb_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const uint16_t x = ev->x0, y = ev->y0;
    if (ui_rect_hit(aj_header_back_rect(), x, y)) { s_ov = s_kb_search ? O_NONE : O_PICK; return APP_REDRAW_FULL; }
    int id = -1;
    for (int i = 0; i <= 44 && id < 0; i++) if (ui_rect_hit(kb_rect(i), x, y)) id = i;
    if (id < 0) return APP_REDRAW_NONE;
    size_t n = strlen(s_name);
    if (id <= 42) {
        if (id < 40 || id == 41) {
            if (n < 24 && !(id == 41 && n == 0)) { s_name[n] = id == 41 ? ' ' : kb_chars()[id]; s_name[n + 1] = 0; }
        } else if (id == 40) s_upper = !s_upper;
        else if (n) s_name[n - 1] = 0;
        (void)ctx;
        return APP_REDRAW_PAGE;
    }
    if (id == 43) { s_ov = s_kb_search ? O_NONE : O_PICK; return APP_REDRAW_FULL; }
    while (n && s_name[n - 1] == ' ') s_name[--n] = 0;
    if (s_kb_search) {
        // 搜索：确定 = 应用（空 = 取消搜索）。/ Search: OK applies it (empty clears the search).
        snprintf(s_query, sizeof(s_query), "%s", s_name);
        rebuild();
        s_page = 0;
        s_ov = O_NONE;
        return APP_REDRAW_FULL;
    }
    if (!n) return APP_REDRAW_NONE;
    int v = ajie_shelves_add(s_name);
    const aj_book_t* b = ajie_library_at(s_target);
    if (v < 0 || ajie_shelves_set(b, v) != ESP_OK) snprintf(s_toast, sizeof(s_toast), "新建失败，请检查存储卡");
    else snprintf(s_toast, sizeof(s_toast), "已新建「%s」并放入", s_name);
    ajie_shelves_refresh();
    rebuild();
    s_ov = O_NONE;
    return APP_REDRAW_FULL;
}

static app_redraw_t overlay_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const uint16_t x = ev->x0, y = ev->y0;
    switch (s_ov) {
        case O_MENU:
            if (ui_rect_hit(menu_btn(0), x, y)) { s_ov = O_PICK; s_list_page = 0; return APP_REDRAW_PAGE; }
            if (ui_rect_hit(menu_btn(1), x, y)) { s_ov = O_DELETE; return APP_REDRAW_PAGE; }
            if (ui_rect_hit(menu_btn(2), x, y)) { s_ov = O_DETAIL; return APP_REDRAW_PAGE; }
            if (ui_rect_hit(menu_btn(3), x, y) || !ui_rect_hit(card_at(MENU_Y, MENU_H), x, y)) { s_ov = O_NONE; return APP_REDRAW_PAGE; }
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
        case O_PICK: case O_FILTER: return list_gesture(ev);
        case O_KB: return kb_gesture(ctx, ev);
        default: return APP_REDRAW_NONE;
    }
}

static app_redraw_t shelf_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (s_ov != O_NONE) return overlay_gesture(ctx, ev);
    if (ev->type == UI_GESTURE_LONG_PRESS && s_scanned) {
        int slot = slot_at(ev->x0, ev->y0);
        if (slot < 0) return APP_REDRAW_NONE;
        s_toast[0] = 0;
        s_target = lib_index(s_page * per_page() + slot);
        s_ov = O_MENU;
        return APP_REDRAW_PAGE;
    }
    if (s_toast[0] && ev->type == UI_GESTURE_TAP) { s_toast[0] = 0; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R) { ctx->request_app = &app_ajie_home; return APP_REDRAW_NONE; }
    if (ev->type == UI_GESTURE_SWIPE_U) return turn(1);
    if (ev->type == UI_GESTURE_SWIPE_D) return turn(-1);
    if (ev->type != UI_GESTURE_TAP || !s_scanned) return APP_REDRAW_NONE;
    const uint16_t x = ev->x0, y = ev->y0;
    if (ajie_library_count() == 0) {
        if (y > top_y() && y < top_y() + 200) ctx->request_app = &app_ajie_transfer;
        return APP_REDRAW_NONE;
    }
    if (ui_rect_hit_pad(chip_rect(0), x, y)) {  // 搜索 / Search
        snprintf(s_name, sizeof(s_name), "%.*s", (int)sizeof(s_name) - 1, s_query);
        s_kb_search = true;
        s_upper = false;
        s_ov = O_KB;
        return APP_REDRAW_FULL;
    }
    if (ui_rect_hit_pad(chip_rect(1), x, y)) {  // 视图轮换 / Cycle the view
        s_view = (s_view + 1) % VIEW_COUNT;
        ajie_prefs_set_shelf_view(s_view);
        s_page = 0;
        return APP_REDRAW_PAGE;
    }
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
    const int slot = slot_at(x, y);
    if (slot >= 0) ajie_open_book_from(ctx, ajie_library_at(lib_index(s_page * per_page() + slot)), cell_cover(slot));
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
};
