/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 字体：两个页签“阅读字体 / 系统字体”。上方用该槽的字体排一段样张，下方列出内置字体和
 * TF 卡 fonts 文件夹里的 TTF，点一下给当前页签的槽换字体；列表第一行进入“下载字体”。
 * 系统字体常驻内存，只收内置或不超过 6 MB 的文件，大字体只能当阅读字体。
 * AJie fonts: two tabs, "reading font" and "system font". A specimen in that slot's font on top,
 * then the built-in font and TTFs from the TF fonts folder; a tap switches the tab's slot. The
 * first row opens "download fonts". The system font stays resident, so it takes only built-in
 * or files up to 6 MB; bigger fonts are reading-only.
 */
#include <stdio.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_ui.h"
#include "app.h"
#include "esp_log.h"
#include "read_pico_sd.h"
#include "settings.h"
#include "ttf_font.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

static const char* TAG = "ajie_fonts";

#define TAB_Y (AJ_BODY_TOP + 6)
#define TAB_H 76
#define SAMPLE_Y (TAB_Y + TAB_H + 18)
#define SAMPLE_H 220
#define LIST_Y (SAMPLE_Y + SAMPLE_H + 16)
#define ROWS ((AJ_H - LIST_Y - 110) / AJ_ROW_H)

static int s_page;
static int s_count;  // 含内置 / including built-in
static int s_tab = TTF_SLOT_READ;  // 默认阅读页签，离开后记住 / Reading tab by default, remembered
static char s_msg[96];

// 列表行 = 下载字体 + 内置 + 卡上字体；k = 0 是下载入口。/ Rows = download entry + built-in + card fonts; k = 0 is the store.
#define ITEMS (s_count + 1)
static EpdRect s_hit[16];
static EpdRect s_tab_hit[2];

static bool is_current(int slot, int i) {
    if (i == 0) return ttf_slot_is_builtin(slot);
    const ttf_font_item_t* it = ttf_font_item(i - 1);
    return it && ttf_slot_ready(slot) && !ttf_slot_is_builtin(slot) && !strcmp(ttf_slot_path(slot), it->path);
}

// 系统页签里放不下的字体。/ Fonts too big for the system tab.
static bool too_big(int i) {
    if (i == 0) return false;
    const ttf_font_item_t* it = ttf_font_item(i - 1);
    return it && it->size > TTF_SYS_MAX_BYTES;
}

static void draw_tabs(uint8_t* fb) {
    static const char* const names[2] = { "阅读字体", "系统字体" };
    static const int order[2] = { TTF_SLOT_READ, TTF_SLOT_SYS };
    const int gap = 20;
    const int w = (AJ_W - 2 * AJ_MARGIN - gap) / 2;
    for (int k = 0; k < 2; k++) {
        EpdRect r = { AJ_MARGIN + k * (w + gap), TAB_Y, w, TAB_H };
        aj_button(fb, r, names[k], s_tab == order[k]);
        s_tab_hit[k] = r;
    }
}

// 覆盖率抽样：常用字、次常用字、生僻字、标点、假名、书名号等；读字体文件的 cmap 算占比，结果按列表序缓存。
// Coverage sample: common, mid-frequency and rare hanzi, punctuation, kana, brackets; the share is read from the font file's cmap and cached by list index.
static const char* const k_cov_sample =
    "的一是不了人我在有他这中大来上国个到说们为子和你地出道也时年得就那要下以生会自着去之过家学对可她里后小么心多天而能好都然没日于起还发成事只作当想看文无开手十用主行方又如前所本见经头面公同三已老从动两长知民样现分将外但身些与高意进把法此实回二理美点月明其种声全工已话儿者向情部正名定女问力机给等几很业最间新什写使"
    "魑魅魍魉饕餮龘犇骉鬱纛囍旮旯咂嚯嘚睿曌檍璐翀玥"
    "，。、；：？！“”‘’（）《》〈〉「」『』【】…—·"
    "あいうえおかきくけこさしすせそたちつてとなにぬねのはひふへほまみむめもやゆよらりるれろわをんアイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワヲン"
    "ABCabc0123456789";
static int8_t s_cov[TTF_FONT_MAX + 1];
static const char* cov_label(int i) {
    if (i <= 0) return "覆盖 高";  // 内置字体含 GB2312 一二级 / The built-in font carries GB2312 levels 1 and 2
    if (s_cov[i] == -2) {
        const ttf_font_item_t* it = ttf_font_item(i - 1);
        const int c = it ? ttf_font_file_coverage(it->path, k_cov_sample) : -1;
        s_cov[i] = c < 0 ? -1 : (int8_t)c;
    }
    if (s_cov[i] < 0) return NULL;
    return s_cov[i] >= 97 ? "覆盖 高" : s_cov[i] >= 85 ? "覆盖 中" : "覆盖 低";
}

static void fonts_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    char right[24];
    snprintf(right, sizeof(right), "%d 款", s_count);
    aj_header(fb, "字体", true, right);
    draw_tabs(fb);

    EpdRect card = { AJ_MARGIN, SAMPLE_Y, AJ_W - 2 * AJ_MARGIN, SAMPLE_H };
    aj_card(fb, card);
    const int bg = 15;
    char cap[96];
    snprintf(cap, sizeof(cap), "%s：%s", s_tab == TTF_SLOT_READ ? "正文" : "界面", ttf_slot_display_name(s_tab));
    aj_text_t(fb, card.x + 30, card.y + 22, AJ_PX_TINY, cap, false, AJ_T_HINT, bg);
    // 样张用这个页签的字体画。/ The specimen is drawn in this tab's font.
    const int prev = ttf_use_slot(s_tab);
    aj_text_t(fb, card.x + 30, card.y + 62, 48, "天光云影共徘徊", false, AJ_T_INK, bg);
    aj_text_wrap_t(fb, card.x + 30, card.y + 136, card.width - 60, AJ_PX_SMALL, AJ_PX_SMALL + 12,
                   "半亩方塘一鉴开，问渠那得清如许？为有源头活水来。", 2, false, AJ_T_SUB, bg);
    ttf_use_slot(prev);

    memset(s_hit, 0, sizeof(s_hit));
    int y = LIST_Y;
    const int rows = ROWS;
    for (int k = 0; k < rows && k < 16; k++) {
        int v = s_page * rows + k;
        if (v >= ITEMS) break;
        bool last = k == rows - 1 || v == ITEMS - 1;
        if (v == 0) {
            y = aj_list_row(fb, y, AJ_ICON_WIFI, "下载字体", "开源免费", true, last, &s_hit[k]);
            continue;
        }
        int i = v - 1;
        const char* name = i == 0 ? "内置字体" : ttf_font_item(i - 1)->name;
        bool cur = is_current(s_tab, i);
        const char* value = cur ? "使用中" : (s_tab == TTF_SLOT_SYS && too_big(i)) ? "超过 6 MB" : cov_label(i);
        y = aj_list_row(fb, y, cur ? AJ_ICON_CHECK : AJ_ICON_FONT, name, value, false, last, &s_hit[k]);
    }
    if (s_count == 1) {
        aj_text_center_t(fb, AJ_W / 2, y + 40, AJ_PX_SMALL, "TTF 放进 TF 卡 fonts 文件夹，或用传书网页上传", false,
                         AJ_T_SUB, 15);
    }
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, AJ_H - 100, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);
    else {
        uint32_t miss = 0, total = 0;
        ttf_miss_stats(&miss, &total);
        if (total >= 50 && miss > 0) {
            char m[64];
            snprintf(m, sizeof(m), "最近缺字 %u / %u（%u%%）", (unsigned)miss, (unsigned)total, (unsigned)(miss * 100 / total));
            aj_text_center_t(fb, AJ_W / 2, AJ_H - 100, AJ_PX_SMALL, m, false, AJ_T_INK, 15);
        }
    }
    int pages = (ITEMS + rows - 1) / rows;
    aj_dots(fb, AJ_W / 2, AJ_H - 46, pages, s_page);
}

static void fonts_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    read_pico_sd_info_t sd = {0};
    read_pico_sd_get_info(&sd);
    s_count = 1 + (sd.mounted ? ttf_font_scan() : 0);
    s_page = 0;
    s_msg[0] = 0;
    memset(s_cov, -2, sizeof(s_cov));
}

static void fonts_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t pick(int i) {
    if (is_current(s_tab, i)) return APP_REDRAW_NONE;
    const ttf_font_item_t* it = i == 0 ? NULL : ttf_font_item(i - 1);
    if (i != 0 && !it) return APP_REDRAW_NONE;
    if (s_tab == TTF_SLOT_SYS && too_big(i)) {
        snprintf(s_msg, sizeof(s_msg), "超过 6 MB，不适合当系统字体");
        return APP_REDRAW_PAGE;
    }
    esp_err_t err = ttf_slot_select(s_tab, it ? it->path : NULL);
    if (err == ESP_ERR_INVALID_SIZE) {
        snprintf(s_msg, sizeof(s_msg), "超过 6 MB，不适合当系统字体");
        return APP_REDRAW_PAGE;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "font %s: %s", it ? it->path : TTF_FONT_BUILTIN, esp_err_to_name(err));
        snprintf(s_msg, sizeof(s_msg), "这个字体打不开，已换回原来的字体");
    } else {
        s_msg[0] = 0;
    }
    // 系统字体一换整个界面都要重画。/ A system font change redraws the whole UI.
    return APP_REDRAW_FULL;
}

static app_redraw_t fonts_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int rows = ROWS;
    int pages = (ITEMS + rows - 1) / rows;
    if (ev->type == UI_GESTURE_SWIPE_L && s_page + 1 < pages) { s_page++; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R && s_page > 0) { s_page--; return APP_REDRAW_PAGE; }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    for (int k = 0; k < 2; k++) {
        const int slot = k == 0 ? TTF_SLOT_READ : TTF_SLOT_SYS;
        if (!ui_rect_hit(s_tab_hit[k], ev->x0, ev->y0)) continue;
        if (s_tab == slot) return APP_REDRAW_NONE;
        s_tab = slot;
        s_msg[0] = 0;
        return APP_REDRAW_PAGE;
    }
    for (int k = 0; k < rows && k < 16; k++) {
        if (!s_hit[k].height || !ui_rect_hit(s_hit[k], ev->x0, ev->y0)) continue;
        int v = s_page * rows + k;
        if (v == 0) { ctx->request_app = &app_ajie_fontstore; return APP_REDRAW_NONE; }
        return pick(v - 1);
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_fonts = {
    .title = "字体 Fonts",
    .detail = "AJie",
    .enter_full = true,
    .on_enter = fonts_enter,
    .on_exit = fonts_exit,
    .render = fonts_render,
    .on_gesture = fonts_gesture,
};
