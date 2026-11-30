/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 设置：顶部设备概况卡，下面按组排成圆角卡片，每行左边黑底图标、右边开关 / 取值 / 箭头。
 * 一屏放不下就上下滑分页。点开关或取值直接切换，点箭头行进入子页。
 *
 * AJie settings: a device summary card on top, then grouped rounded cards; each row has a dark
 * icon tile on the left and a switch / value / chevron on the right. Swipe up and down to page.
 * Tapping a switch or value toggles it; chevron rows open a sub-page.
 *
 * 冻结：危险操作（清空统计、恢复默认、退出登录）要连点两次确认。
 * Frozen: Destructive actions (clear stats, reset, log out) need a second tap to confirm.
 */
#include <dirent.h>
#include <stdio.h>
#include <string.h>

#include "ajie_common.h"
#include "ajie_lock_pages.h"
#include "ajie_achievements.h"
#include "ajie_alarm.h"
#include "ajie_guard.h"
#include "ajie_library.h"
#include "ajie_notes_export.h"
#include "ajie_prefs.h"
#include "ajie_reliability.h"
#include "ajie_update.h"
#include "ajie_stats.h"
#include "ajie_sysx.h"
#include "ajie_ui.h"
#include "ajie_widgets.h"
#include "app.h"
#include "app_transfer.h"
#include "app_registry.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include "read_pico_sd.h"
#include "read_pico_transfer.h"
#include "settings.h"
#include "sleep.h"
#include "ttf_font.h"
#include "ui_gesture.h"
#include "ajie_i18n.h"
#include "ajie_overlay.h"
#include "display.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "weread.h"

typedef enum {
    I_STYLE, I_CLOCK, I_TZ, I_HOMEW, I_HOMECARDS, I_SAVER, I_REFMODE, I_REFRESH,
    I_FONT, I_SIZE, I_ANIM, I_KEYTURN, I_PWRTURN, I_PWRDBL, I_SHAKE,
    I_AUTO, I_SLEEPMODE, I_PICKUP, I_LOWBAT, I_TCATCH,
    I_FX_FOCUS, I_FX_BREAK, I_FX_DND, I_FX_OFF, I_FX_ON,
    I_WIFI, I_TRANSFER, I_TIME, I_WEREAD, I_LOGOUT, I_NETDIAG,
    I_STATS, I_GOAL, I_ACHPOP, I_STATS_RESET,
    I_STORAGE, I_COVERS,
    I_GENCOV, I_NOTESX, I_NDAV,  // 生成封面、导出阅读笔记、笔记推送 WebDAV / generated covers, export reading notes, push notes to WebDAV
    I_ABOUT, I_SELFTEST, I_RESET, I_UPDATE, I_DIAG,
    I_SYSX,  // AJie 系统功能（磁贴、常亮、截屏、USB/Calibre、同步）/ AJie system extras
    // AJie 用户、密码与主题 / AJie users, passcodes and theme
    I_USERS, I_KIDMODE, I_SECURITY, I_TH_ICON, I_TH_DECO, I_TH_CLOCK, I_TH_POEM, I_TH_PACK,
    I_TXTCLR,  // AJie 文字清晰度 / AJie text clarity
    I_DEGHOST,  // AJie 去残影 / AJie deghost
    I_NIGHT,  // AJie 夜间模式（全局反色）/ AJie night mode (global invert)
    I_FR_MODE, I_FR_STYLE,  // AJie 图片锁屏：换图方式、样式 / AJie picture lock: pick mode, style
    I_SMART, I_SETTLE, I_GRAYCAL,  // AJie 智能刷新、静置整理、灰阶条校准 / AJie smart present, idle settle, gray-ramp calibration
    I_IMG_DITHER, I_IMG_GAMMA, I_IMG_LEVELS,  // AJie 图片显示：抖动、灰阶曲线、自动色阶 / AJie image display: dither, gray curve, auto levels
    I_OV_BG, I_OV_POS, I_OV_PICK,  // AJie 透明图片屏保：背景、位置、换图 / AJie transparent-picture saver: background, position, pick
    I_ADV, I_LEAN,  // AJie 高级设置入口、精简模式 / AJie advanced-settings entry, lean mode
    I_NVS, I_NVSCLEAN,  // AJie 设备存储空间（NVS）与一键清理 / AJie device storage (NVS) and one-tap clean
    I_DEVNAME, I_LANG, I_UISIZE, I_ONBOARD,  // AJie 语言、界面大小、新手引导 / AJie language, UI size, first-run guide
    I_COUNT,
} item_id_t;

static const char* const k_dither_names[3] = { "有序 4×4（默认）", "有序 8×8", "蓝噪声" };
static const char* const k_gamma_names[5] = { "不调整", "轻微加深（默认）", "加深", "提亮", "强加深" };

typedef enum { K_VALUE, K_LINK, K_SWITCH, K_ACTION } kind_t;

typedef struct { item_id_t id; aj_icon_t icon; const char* label; kind_t kind; } item_t;
// adv = 0：常用页；adv = 1：“高级设置”页。每组一句话说明画在组标题条里。
// adv = 0: the common page; adv = 1: the "Advanced settings" page. A one-line note per group is drawn in the title bar.
typedef struct { const char* title; const char* desc; uint8_t adv; item_t items[12]; int n; } group_t;

static const group_t k_groups[] = {
    /* ---- 常用 / Common ---- */
    { "阅读与屏幕", "字体、字号、刷新与屏保", 0,
      { { I_FONT, AJ_ICON_FONT, "字体", K_LINK }, { I_SIZE, AJ_ICON_TEXTSIZE, "正文字号", K_VALUE },
        { I_REFMODE, AJ_ICON_REFRESH, "刷新方式", K_VALUE }, { I_NIGHT, AJ_ICON_SLEEP, "夜间模式（反色）", K_SWITCH },
        { I_SAVER, AJ_ICON_SCREENSAVER, "屏保", K_VALUE } }, 5 },
    { "休眠", "多久休眠，怎么休眠", 0,
      { { I_AUTO, AJ_ICON_CLOCK, "自动休眠", K_VALUE }, { I_SLEEPMODE, AJ_ICON_SLEEP, "休眠方式", K_VALUE } }, 2 },
    { "网络", "连网、传书与时区", 0,
      { { I_WIFI, AJ_ICON_WIFI, "Wi-Fi", K_LINK }, { I_TRANSFER, AJ_ICON_TRANSFER, "传书", K_LINK },
        { I_TZ, AJ_ICON_CLOCK, "时区", K_VALUE } }, 3 },
    { "系统", "用户、更新与更多选项", 0,
      { { I_DEVNAME, AJ_ICON_INFO, "设备名称", K_VALUE }, { I_LANG, AJ_ICON_INFO, "语言 / Language", K_VALUE },
        { I_UISIZE, AJ_ICON_TEXTSIZE, "界面大小", K_VALUE },
        { I_USERS, AJ_ICON_USER, "用户", K_LINK }, { I_UPDATE, AJ_ICON_REFRESH, "固件更新", K_LINK },
        { I_ADV, AJ_ICON_APPS, "高级设置", K_LINK } }, 6 },
    /* ---- 高级 / Advanced ---- */
    { "精简", "只留阅读相关的应用", 1, { { I_LEAN, AJ_ICON_LIBRARY, "精简模式", K_SWITCH } }, 1 },
    { "首页与外观", "首页卡片与文字清晰度", 1,
      { { I_CLOCK, AJ_ICON_DIAL, "时钟样式", K_VALUE }, { I_HOMEW, AJ_ICON_WIDGETS, "首页组件", K_VALUE },
        { I_HOMECARDS, AJ_ICON_WIDGETS, "首页卡片组", K_VALUE }, { I_TXTCLR, AJ_ICON_FONT, "文字清晰度", K_VALUE } }, 4 },
    { "图片", "封面与插图的显示效果", 1,
      { { I_IMG_DITHER, AJ_ICON_SCREENSAVER, "图片抖动", K_VALUE }, { I_IMG_GAMMA, AJ_ICON_SCREENSAVER, "灰阶曲线", K_VALUE },
        { I_IMG_LEVELS, AJ_ICON_SCREENSAVER, "图片自动色阶", K_SWITCH }, { I_GRAYCAL, AJ_ICON_SCREENSAVER, "灰阶条校准", K_LINK },
        { I_GENCOV, AJ_ICON_LIBRARY, "生成封面", K_SWITCH } }, 5 },
    { "主题", "图标、装饰与屏保素材", 1,
      { { I_TH_ICON, AJ_ICON_APPS, "图标风格", K_VALUE }, { I_TH_DECO, AJ_ICON_WIDGETS, "装饰密度", K_VALUE },
        { I_TH_CLOCK, AJ_ICON_CLOCK, "首页时钟", K_VALUE }, { I_TH_POEM, AJ_ICON_WEREAD, "开机诗句", K_VALUE },
        { I_TH_PACK, AJ_ICON_SCREENSAVER, "屏保图片包", K_VALUE },
        { I_FR_MODE, AJ_ICON_SCREENSAVER, "图片锁屏换图", K_VALUE }, { I_FR_STYLE, AJ_ICON_SCREENSAVER, "图片锁屏样式", K_VALUE },
        { I_OV_BG, AJ_ICON_SCREENSAVER, "透明图片背景", K_VALUE }, { I_OV_POS, AJ_ICON_SCREENSAVER, "透明图片位置", K_VALUE },
        { I_OV_PICK, AJ_ICON_SCREENSAVER, "透明图片换图", K_VALUE } }, 10 },
    { "阅读操作", "开书动画与翻页方式", 1,
      { { I_ANIM, AJ_ICON_LIBRARY, "开书动画", K_SWITCH }, { I_KEYTURN, AJ_ICON_CHEVRON, "阅读时按键翻页", K_SWITCH },
        { I_PWRTURN, AJ_ICON_CHEVRON, "电源键翻页", K_SWITCH }, { I_PWRDBL, AJ_ICON_CHEVRON, "电源键双击上一页", K_SWITCH },
               { I_SHAKE, AJ_ICON_SHAKE, "晃动翻页", K_SWITCH } }, 5 },
    { "电源与刷新", "唤醒、省电与残影", 1,
      { { I_PICKUP, AJ_ICON_POWER, "拿起唤醒", K_SWITCH }, { I_LOWBAT, AJ_ICON_POWER, "低电量省电", K_SWITCH },
        { I_DEGHOST, AJ_ICON_SCREENSAVER, "去残影（不闪）", K_SWITCH }, { I_SMART, AJ_ICON_REFRESH, "智能刷新", K_SWITCH },
        { I_SETTLE, AJ_ICON_REFRESH, "静置整理（不闪）", K_SWITCH },
        { I_TCATCH, AJ_ICON_CHEVRON, "刷屏时补发点按（实验）", K_SWITCH } }, 6 },
    { "效率", "番茄钟与定时开关机", 1,
      { { I_FX_FOCUS, AJ_ICON_TIMER, "番茄专注时长", K_VALUE }, { I_FX_BREAK, AJ_ICON_TIMER, "番茄休息时长", K_VALUE },
        { I_FX_DND, AJ_ICON_SLEEP, "夜间勿扰", K_VALUE }, { I_FX_OFF, AJ_ICON_POWER, "定时关机", K_VALUE },
        { I_FX_ON, AJ_ICON_POWER, "定时开机", K_VALUE } }, 5 },
    { "账号", "微信读书、对时与诊断", 1,
      { { I_TIME, AJ_ICON_CLOCK, "联网自动对时", K_SWITCH }, { I_WEREAD, AJ_ICON_WEREAD, "微信读书", K_LINK },
        { I_LOGOUT, AJ_ICON_USER, "退出微信读书", K_ACTION }, { I_NETDIAG, AJ_ICON_WIFI, "网络诊断", K_LINK } }, 4 },
    { "用户与安全", "儿童模式与密码", 1,
      { { I_KIDMODE, AJ_ICON_USER, "儿童模式", K_LINK }, { I_SECURITY, AJ_ICON_LOCK, "密码与安全", K_LINK } }, 2 },
    { "阅读统计", "统计、目标与成就", 1,
      { { I_STATS, AJ_ICON_CHART, "查看统计", K_LINK }, { I_GOAL, AJ_ICON_CLOCK, "每日目标", K_VALUE },
        { I_ACHPOP, AJ_ICON_CHECK, "成就弹窗", K_SWITCH }, { I_STATS_RESET, AJ_ICON_TRASH, "清空统计", K_ACTION } }, 4 },
    { "存储", "存储卡与设备存储空间", 1,
      { { I_STORAGE, AJ_ICON_STORAGE, "存储卡", K_LINK }, { I_COVERS, AJ_ICON_TRASH, "清理封面缓存", K_ACTION },
        { I_NVS, AJ_ICON_STORAGE, "设备存储空间", K_ACTION }, { I_NVSCLEAN, AJ_ICON_TRASH, "清理存储空间", K_ACTION },
        { I_NOTESX, AJ_ICON_LIBRARY, "导出阅读笔记", K_ACTION }, { I_NDAV, AJ_ICON_WIFI, "笔记同步到 WebDAV", K_SWITCH } }, 6 },
    { "维护", "刷新、自检与恢复", 1,
      { { I_REFRESH, AJ_ICON_REFRESH, "整屏刷新", K_ACTION }, { I_ONBOARD, AJ_ICON_CHECK, "新手引导", K_LINK }, { I_ABOUT, AJ_ICON_INFO, "关于本机", K_LINK },
        { I_SELFTEST, AJ_ICON_CHECK, "设备自检", K_LINK }, { I_DIAG, AJ_ICON_CHECK, "诊断与恢复", K_LINK },
        { I_SYSX, AJ_ICON_APPS, "系统功能", K_LINK }, { I_RESET, AJ_ICON_REFRESH, "恢复默认设置", K_ACTION } }, 7 },
};
#define GROUPS ((int)(sizeof(k_groups) / sizeof(k_groups[0])))

#define ROW_H (aj_ui_large() ? 108 : 92)
#define GROUP_GAP 18
#define GROUP_TITLE 56
#define PROFILE_H 150
#define PAGE_BOTTOM (AJ_H - 70)

static int s_page;
static int s_pages;
static bool s_adv;        ///< 当前显示“高级设置”页 / The "Advanced settings" page is showing
static bool s_keep_adv;   ///< 刚打开了子页，回来时留在高级页 / A sub-page was just opened; coming back stays on the advanced page
static int64_t s_exit_us; ///< 上次离开设置页的时间 / When the settings page was last left
static EpdRect s_hit[I_COUNT];
static item_id_t s_confirm = I_COUNT;
static char s_toast[64];

// 按行排版：一页放不下的组接到下一页（标题不变），每页都排到底；最后一页行高略放大。
// Row flow: a group that does not fit continues on the next page (same title), so every page fills
// to the bottom; the last page's rows are slightly taller.
#define MAX_SEGS (GROUPS * 2 + 8)
#define MAX_PAGES 12
typedef struct { uint8_t g, r0, r1, page; } seg_t;
static seg_t s_seg[MAX_SEGS];
static int s_nseg;
static int s_row_h[MAX_PAGES];

static int page_top(int page) { return AJ_BODY_TOP + (page == 0 && !s_adv ? PROFILE_H + GROUP_GAP : 0); }

static void paginate(void) {
    int page = 0, y = page_top(0);
    s_nseg = 0;
    for (int g = 0; g < GROUPS; g++) {
        if ((k_groups[g].adv != 0) != s_adv) continue;
        int r = 0;
        while (r < k_groups[g].n) {
            // 标题加至少一行放不下就换页。/ New page when the title plus one row does not fit.
            if (y + GROUP_TITLE + ROW_H > PAGE_BOTTOM && page + 1 < MAX_PAGES) { page++; y = page_top(page); }
            y += GROUP_TITLE;
            int r0 = r;
            while (r < k_groups[g].n && y + ROW_H <= PAGE_BOTTOM) { y += ROW_H; r++; }
            if (r == r0) { y += ROW_H; r++; }  // 极端情况：硬放一行 / Degenerate case: force one row
            if (s_nseg < MAX_SEGS) s_seg[s_nseg++] = (seg_t){ (uint8_t)g, (uint8_t)r0, (uint8_t)r, (uint8_t)page };
            y += GROUP_GAP;
        }
    }
    s_pages = page + 1;
    // 每页行高：前面的页按剩余空间均摊（不超过 1.15 倍），最后一页不超过 1.3 倍。
    // Row height per page: spread leftover space (at most 1.15x), the last page at most 1.3x.
    for (int pg = 0; pg < s_pages; pg++) {
        int rows = 0, fixed = 0;
        for (int i = 0; i < s_nseg; i++) {
            if (s_seg[i].page != pg) continue;
            rows += s_seg[i].r1 - s_seg[i].r0;
            fixed += GROUP_TITLE + GROUP_GAP;
        }
        int h = rows ? (PAGE_BOTTOM - page_top(pg) - fixed) / rows : ROW_H;
        const int cap = pg + 1 == s_pages ? ROW_H * 13 / 10 : ROW_H * 115 / 100;
        s_row_h[pg] = h < ROW_H ? ROW_H : h > cap ? cap : h;
    }
}

/* ---- 取值 / Values ---- */

static const char* sleep_mode_label(app_sleep_mode_t m) {
    switch (m) {
        case APP_SLEEP_LIGHT: return "浅睡（秒醒，较耗电）";
        case APP_SLEEP_DEEP: return "深睡（短按唤醒，省电）";
        case APP_SLEEP_OFF: return "关机（长按 1 秒开机）";
        default: return "";
    }
}

static bool switch_on(item_id_t id) {
    switch (id) {
        case I_SHAKE: return app_settings_book_shake();
        case I_ANIM: return ajie_prefs_open_anim();
        case I_ACHPOP: return ajie_achievements_popup_enabled();
        case I_KEYTURN: return ajie_prefs_key_turn();
        case I_PWRTURN: return ajie_prefs_pwr_turn();
        case I_PWRDBL: return ajie_prefs_pwr_dbl();
        case I_NIGHT: return ajie_prefs_night();
        case I_DEGHOST: return ajie_prefs_deghost() != 0;
        case I_SMART: return ajie_prefs_smart_refresh();
        case I_SETTLE: return ajie_prefs_idle_settle();
        case I_IMG_LEVELS: return ajie_prefs_img_levels();
        case I_GENCOV: return ajie_prefs_gen_cover();
        case I_NDAV: return ajie_prefs_notes_dav();
        case I_PICKUP: return app_settings_pickup_wake();
        case I_TIME: return ajie_prefs_auto_time();
        case I_LOWBAT: return ajie_rel_lowbat_saver();
        case I_TCATCH: return ajie_prefs_touch_catch();
        case I_LEAN: return ajie_prefs_lean();
        default: return false;
    }
}

// 效率组的设置项对应的选项表。/ The option table behind each item of the 效率 group.
static int fx_of(item_id_t id) {
    switch (id) {
        case I_FX_FOCUS: return AJ_FX_FOCUS;
        case I_FX_BREAK: return AJ_FX_BREAK;
        case I_FX_DND: return AJ_FX_DND;
        case I_FX_OFF: return AJ_FX_OFF;
        case I_FX_ON: return AJ_FX_ON;
        default: return -1;
    }
}

// 主题取值名；i < 0 取当前值。/ Theme option names; i < 0 means the current value.
static void theme_label(item_id_t id, int i, char* out, size_t n) {
    static const char* const icon[2] = { "线条", "实心" };
    static const char* const deco[3] = { "简洁", "标准", "丰富" };
    static const char* const clk[2] = { "大", "小" };
    static const char* const poem[2] = { "内置", "自定义（传书网页上传）" };
    switch (id) {
        case I_TH_ICON: snprintf(out, n, "%s", icon[(i < 0 ? ajie_prefs_icon_style() : i) % 2]); break;
        case I_TH_DECO: snprintf(out, n, "%s", deco[(i < 0 ? ajie_prefs_deco() : i) % 3]); break;
        case I_TH_CLOCK: snprintf(out, n, "%s", clk[(i < 0 ? ajie_prefs_clock_size() : i) % 2]); break;
        case I_TH_POEM:
            snprintf(out, n, "%s", poem[(i < 0 ? ajie_prefs_poems() : i) % 2]);
            if (i < 0) { char* p = strstr(out, "（"); if (p) *p = 0; }
            break;
        case I_TH_PACK:
            if (i < 0) snprintf(out, n, "%s", ajie_prefs_saver_pack()[0] ? ajie_prefs_saver_pack() : "全部");
            else if (i == 0) snprintf(out, n, "全部图片（screensaver 根目录）");
            else snprintf(out, n, "%s", ajie_guard_pack_name(i - 1));
            break;
        default: out[0] = 0; break;
    }
}

static void value_of(item_id_t id, char* v, size_t n) {
    v[0] = 0;
    if (fx_of(id) >= 0) ajie_fx_opt_label((aj_fx_opt_t)fx_of(id), ajie_fx_opt_current((aj_fx_opt_t)fx_of(id)), v, (int)n);
    switch (id) {
        case I_STYLE: snprintf(v, n, "%s", ajie_style_name(ajie_prefs_style())); break;
        case I_CLOCK: snprintf(v, n, "%s", ajie_clock_style_name(ajie_prefs_clock_style())); break;
        case I_TZ: {
            char z[16];
            ajie_tz_name(ajie_prefs_tz_offset_min(), z, sizeof(z));
            if (ajie_prefs_tz_auto()) snprintf(v, n, aj_tr("自动 · %s"), z); else snprintf(v, n, "%s", z);
            break;
        }
        case I_HOMEW: snprintf(v, n, "%s", ajie_prefs_home_widget() == AJ_HOME_RECENT ? "仅在读卡" : ajie_home_widget_name(ajie_prefs_home_widget())); break;
        case I_HOMECARDS: {
            const uint32_t m = ajie_prefs_home_cards() | (1u << ajie_prefs_home_widget());
            int c = 0;
            for (int i = 0; i < AJ_HOME_COUNT; i++) if ((m >> i) & 1 && i != AJ_HOME_RECENT) c++;
            snprintf(v, n, aj_tr("%d 张"), c);
            break;
        }
        case I_DEVNAME: snprintf(v, n, "%s", ajie_prefs_device_name()); break;
        case I_LANG: snprintf(v, n, "%s", ajie_i18n_lang_name(ajie_i18n_lang())); break;
        case I_UISIZE: snprintf(v, n, "%s", ajie_i18n_ui_large() ? "大" : "标准"); break;
        case I_SAVER: snprintf(v, n, "%s", ajie_saver_name(ajie_prefs_saver())); break;
        case I_FR_MODE: {
            static const char* const m[3] = { "随机一张", "按顺序", "固定" };
            snprintf(v, n, "%s", m[ajie_prefs_frame_mode() % 3]);
            break;
        }
        case I_FR_STYLE: snprintf(v, n, "%s", ajie_prefs_frame_style() == 1 ? "叠加日期和时间" : ajie_prefs_frame_style() == 2 ? "叠加仅日期" : "铺满屏幕"); break;
        case I_IMG_DITHER: snprintf(v, n, "%s", k_dither_names[ajie_prefs_img_dither() % 3]); break;
        case I_IMG_GAMMA: snprintf(v, n, "%s", k_gamma_names[ajie_prefs_img_gamma() % 5]); break;
        case I_OV_BG: snprintf(v, n, "%s", ajie_prefs_overlay_bg() ? "纯白底" : "休眠前那一页"); break;
        case I_OV_POS: {
            static const char* const m[3] = { "居中", "右下角", "铺满屏幕" };
            snprintf(v, n, "%s", m[ajie_prefs_overlay_pos() % 3]);
            break;
        }
        case I_OV_PICK: snprintf(v, n, "%s", ajie_prefs_overlay_pick() ? "按顺序" : "随机一张"); break;
        case I_GOAL: snprintf(v, n, aj_tr("%d 分钟"), ajie_stats_goal_min()); break;
        case I_REFMODE: {
            static const char* const names[3] = { "清晰（换页闪一下）", "柔和（不闪）", "流畅（最快）" };
            snprintf(v, n, "%s", names[ajie_prefs_refresh() % 3]);
            break;
        }
        case I_TXTCLR:
            // 流畅档界面字固定纯黑白（DU 一步到位），这里如实显示。/ Smooth forces binary UI text (exact in one DU); show that.
            if (ajie_prefs_refresh() == 2) snprintf(v, n, "纯黑白（流畅档）");
            else snprintf(v, n, "%s", ttf_render_mode_name((ttf_render_mode_t)ajie_prefs_text_clarity()));
            break;
        case I_FONT: ttf_font_summary(v, n); break;
        case I_SIZE: snprintf(v, n, "%d", app_settings_book_px()); break;
        case I_AUTO: {
            int m = ajie_prefs_auto_sleep_min();
            if (m) snprintf(v, n, aj_tr("%d 分钟"), m); else snprintf(v, n, "从不");
            break;
        }
        case I_SLEEPMODE: {
            // 行内只显示括号前的短名。/ The row shows only the short name before the parenthesis.
            snprintf(v, n, "%s", sleep_mode_label(app_settings_sleep_mode()));
            char* paren = strstr(v, "（");
            if (paren) *paren = 0;
            break;
        }
        case I_WIFI: {
            char ssid[33] = "";
            bool ok = false;
            read_pico_transfer_get_saved_wifi(ssid, &ok);
            snprintf(v, n, "%s", ok ? ssid : "未连接");
            break;
        }
        case I_WEREAD: snprintf(v, n, "%s", weread_logged_in() ? (weread_user_name()[0] ? weread_user_name() : "已登录") : "未登录"); break;
        case I_STATS: {
            aj_stats_t st;
            ajie_stats_get(&st);
            aj_fmt_minutes(v, (int)n, (int)st.total_min);
            break;
        }
        case I_STORAGE: {
            read_pico_sd_info_t info = {0};
            if (read_pico_sd_get_info(&info) == ESP_OK && info.mounted && info.capacity_bytes)
                snprintf(v, n, aj_tr("已用 %u%%"), (unsigned)((info.capacity_bytes - info.free_bytes) * 100 / info.capacity_bytes));
            else snprintf(v, n, "%s", info.present ? "未挂载" : "未插卡");
            break;
        }
        case I_ABOUT: snprintf(v, n, "%s", esp_app_get_description()->version); break;
        case I_USERS: snprintf(v, n, "%s", ajie_guard_user_name()); break;
        case I_KIDMODE: snprintf(v, n, "%s", ajie_guard_kid_on() ? "已打开" : "关"); break;
        case I_SECURITY: snprintf(v, n, "%s", ajie_guard_boot_pin_on() ? "开机密码已开" : "未设开机密码"); break;
        case I_TH_ICON: case I_TH_DECO: case I_TH_CLOCK: case I_TH_POEM: case I_TH_PACK: theme_label(id, -1, v, n); break;
        case I_UPDATE: {
            char ver[24];
            if (ajie_update_available(ver, sizeof(ver))) snprintf(v, n, aj_tr("有新版本 %s"), ver);
            else snprintf(v, n, "%s", esp_app_get_description()->version);
            break;
        }
        case I_DIAG: if (ajie_rel_safe_mode()) snprintf(v, n, "安全模式"); break;
        case I_ADV: snprintf(v, n, "更多选项"); break;
        case I_NVS: {
            const int mf = ajie_rel_nvs_free_pct(), ef = ajie_rel_nvs_ext_free_pct();
            char a[16] = "—", b[16] = "—";
            if (mf >= 0) snprintf(a, sizeof(a), "%d%%", 100 - mf);
            if (ef >= 0) snprintf(b, sizeof(b), "%d%%", 100 - ef);
            snprintf(v, n, aj_tr("主 %s · 扩展 %s"), a, b);
            break;
        }
        case I_NVSCLEAN: if (ajie_rel_nvs_free_pct() >= 0 && ajie_rel_nvs_free_pct() < AJ_NVS_LOW_PCT) snprintf(v, n, "建议清理"); break;
        default: break;
    }
    if (s_confirm == id) snprintf(v, n, "再点一次确认");
}

/* ---- 绘制 / Drawing ---- */

static void draw_switch(uint8_t* fb, int xr, int cy, bool on) { aj_switch(fb, xr, cy, on); }

static void draw_profile(uint8_t* fb) {
    EpdRect c = { AJ_MARGIN, AJ_BODY_TOP, AJ_W - 2 * AJ_MARGIN, PROFILE_H };
    aj_round_fill(fb, c, AJ_RADIUS + 6, AJ_INK);
    aj_round_fill(fb, (EpdRect){ c.x + 28, c.y + 30, 90, 90 }, 24, 0x30);
    char ini[16];
    ajie_prefs_device_initials(ini, sizeof(ini));
    const int ipx = aj_fit_px(ini, 40, 24, 76, true);
    aj_text_center_t(fb, c.x + 73, c.y + 48 + (40 - ipx) / 2, ipx, ini, true, 15, 3);
    const char* brand = ajie_prefs_device_name();
    const int bpx = aj_fit_px(brand, AJ_PX_H2, 28, c.width - 144 - 28, true);
    aj_text_t(fb, c.x + 144, c.y + 32 + (AJ_PX_H2 - bpx) / 2, bpx, brand, true, 15, 0);
    bool chg = false;
    int pct = aj_battery_percent(&chg);
    char line[96], sd[32] = "未插卡";
    read_pico_sd_info_t info = {0};
    if (read_pico_sd_get_info(&info) == ESP_OK && info.mounted && info.capacity_bytes)
        snprintf(sd, sizeof(sd), aj_tr("剩余 %.1f GB"), info.free_bytes / 1073741824.0);
    snprintf(line, sizeof(line), aj_tr("小纸 Pico  ·  电量 %d%%%s  ·  %s"), pct < 0 ? 0 : pct, chg ? "（充电）" : "", sd);
    aj_text_fit_t(fb, c.x + 146, c.y + 92, c.width - 170, AJ_PX_TINY, line, false, 11, 0);
}

static void settings_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, s_adv ? "高级设置" : "设置", true, NULL);
    memset(s_hit, 0, sizeof(s_hit));
    int y = AJ_BODY_TOP;
    if (s_page == 0 && !s_adv) {
        draw_profile(fb);
        y += PROFILE_H + GROUP_GAP;
    }
    const int bg4 = 15;
    const int RH = s_row_h[s_page];
    for (int sg = 0; sg < s_nseg; sg++) {
        if (s_seg[sg].page != s_page) continue;
        const group_t* gr = &k_groups[s_seg[sg].g];
        const int r0 = s_seg[sg].r0, n = s_seg[sg].r1 - r0;
        char title[48];
        snprintf(title, sizeof(title), "%s", gr->title);
        const int title_y = y, title_w = AJ_W - 2 * AJ_MARGIN - (aj_style() == 0 ? 6 : 0);
        y += aj_group_title(fb, AJ_MARGIN, y, title_w, title);
        // 每组一句话说明，画在标题条里、标题右边。/ A one-line note per group, drawn inside the title bar to the right of the title.
        if (gr->desc && gr->desc[0] && aj_style() == 0) {
            const int dx = AJ_MARGIN + 16 + aj_text_w(AJ_PX_SMALL, title, true) + 22;
            const int dw = AJ_MARGIN + title_w - 56 - dx;
            if (dw > 60) aj_text_fit_t(fb, dx, title_y + (44 - AJ_PX_TINY) / 2 - 3, dw, AJ_PX_TINY, gr->desc, false, 15, 0);
        }
        EpdRect card = { AJ_MARGIN, y, AJ_W - 2 * AJ_MARGIN, n * RH };
        aj_card(fb, card);
        for (int i = 0; i < n; i++) {
            const item_t* it = &gr->items[r0 + i];
            const int ry = y + i * RH, cy = ry + RH / 2;
            aj_round_fill(fb, (EpdRect){ card.x + 22, cy - 28, 56, 56 }, 14, it->id == I_STATS_RESET || it->id == I_RESET || it->id == I_LOGOUT ? 0x60 : AJ_INK);
            aj_icon(fb, card.x + 30, cy - 20, it->icon, 40, AJ_WHITE, it->id == I_STATS_RESET || it->id == I_RESET || it->id == I_LOGOUT ? 0x60 : AJ_INK);
            aj_text_t(fb, card.x + 100, cy - AJ_PX_BODY / 2 - 3, AJ_PX_BODY, it->label, false, AJ_T_INK, bg4);
            const int xr = card.x + card.width - 24;
            char v[64];
            value_of(it->id, v, sizeof(v));
            if (it->kind == K_SWITCH) draw_switch(fb, xr, cy, switch_on(it->id));
            else {
                int vx = xr;
                if (it->kind == K_LINK || it->kind == K_VALUE) {
                    aj_icon(fb, xr - 30, cy - 20, AJ_ICON_CHEVRON, 40, AJ_MUTED, AJ_WHITE);
                    vx -= 40;
                }
                if (v[0]) {
                    int maxw = vx - (card.x + 100 + aj_text_w(AJ_PX_BODY, it->label, false) + 24);
                    int w = aj_text_w(AJ_PX_SMALL, v, false);
                    if (w > maxw) w = maxw;
                    aj_text_fit_t(fb, vx - w, cy - AJ_PX_SMALL / 2 - 2, maxw, AJ_PX_SMALL, v, false,
                                  s_confirm == it->id ? AJ_T_INK : AJ_T_SUB, bg4);
                }
            }
            if (i < n - 1) aj_fill(fb, (EpdRect){ card.x + 100, ry + RH - 1, card.width - 124, 2 }, AJ_LINE);
            s_hit[it->id] = (EpdRect){ card.x, ry, card.width, RH };
        }
        y += card.height + GROUP_GAP;
    }
    if (s_toast[0]) aj_text_center_t(fb, AJ_W / 2, AJ_H - 104, AJ_PX_SMALL, s_toast, false, AJ_T_SUB, 15);
    aj_dots(fb, AJ_W / 2, AJ_H - 46, s_pages, s_page);
}

/* ---- 操作 / Actions ---- */

static int clear_covers(void) {
    int n = 0;
    DIR* d = opendir("/sdcard/.ajie/covers");
    if (!d) return 0;
    struct dirent* e;
    char p[300];
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof(p), "/sdcard/.ajie/covers/%s", e->d_name);
        if (remove(p) == 0) n++;
    }
    closedir(d);
    return n;
}

/* ---- 选项页：多选一的设置单开一页列出全部选项 ----
 * Option page: a setting with several choices opens its own page listing all of them. */

static item_id_t s_pick = I_COUNT;  ///< 正在选的设置项 / The setting being picked
static int s_pick_page;
static EpdRect s_pick_hit[16];
static int s_pick_first, s_pick_n;

static const int16_t k_tz_odd[] = { -570, -210, 210, 270, 330, 345, 390, 525, 570, 630, 765, 825 };
static const uint8_t k_sleep_min[] = { 2, 5, 10, 30, 0 };
static const uint8_t k_goals[] = { 15, 30, 45, 60 };
static const uint8_t k_refresh_order[] = { 2, 1, 0 };  // 流畅、柔和、清晰 / smooth, soft, crisp

// 时区第 i 项（0 为自动）；返回偏移分钟。/ Zone option i (0 = auto); returns the offset in minutes.
static int tz_at(int i, int* count) {
    int k = 1, out = 0;
    for (int m = -720; m <= 840; m += 15) {
        bool use = m % 60 == 0;
        for (unsigned j = 0; j < sizeof(k_tz_odd) / sizeof(k_tz_odd[0]); j++) if (k_tz_odd[j] == m) use = true;
        if (!use) continue;
        if (k == i) out = m;
        k++;
    }
    if (count) *count = k;
    return out;
}

static bool pickable(item_id_t id) {
    switch (id) {
        case I_CLOCK: case I_TZ: case I_HOMEW: case I_HOMECARDS: case I_SAVER: case I_REFMODE: case I_TXTCLR:
        case I_SIZE: case I_AUTO: case I_SLEEPMODE: case I_GOAL: return true;
        case I_FX_FOCUS: case I_FX_BREAK: case I_FX_DND: case I_FX_OFF: case I_FX_ON: return true;
        case I_TH_ICON: case I_TH_DECO: case I_TH_CLOCK: case I_TH_POEM: case I_TH_PACK: return true;
        case I_IMG_DITHER: case I_IMG_GAMMA: case I_FR_MODE: case I_FR_STYLE: case I_OV_BG: case I_OV_POS: case I_OV_PICK: return true;
        default: return false;
    }
}

static int opt_count(item_id_t id) {
    int n = 0;
    switch (id) {
        case I_CLOCK: return 3;
        case I_TZ: tz_at(0, &n); return n;
        case I_HOMEW: case I_HOMECARDS: return AJ_HOME_COUNT;
        case I_SAVER: return AJ_SAVER_COUNT;
        case I_REFMODE: return 3;
        case I_TXTCLR: return TTF_RENDER_COUNT;
        case I_SIZE: return 10;
        case I_AUTO: return (int)sizeof(k_sleep_min);
        case I_SLEEPMODE: return 3;
        case I_GOAL: return (int)sizeof(k_goals);
        case I_FX_FOCUS: case I_FX_BREAK: case I_FX_DND: case I_FX_OFF: case I_FX_ON: return ajie_fx_opt_count((aj_fx_opt_t)fx_of(id));
        case I_TH_ICON: case I_TH_CLOCK: case I_TH_POEM: return 2;
        case I_TH_DECO: return 3;
        case I_TH_PACK: return 1 + ajie_guard_pack_count();
        case I_FR_MODE: return 3;
        case I_FR_STYLE: return 3;
        case I_IMG_DITHER: return 3;
        case I_IMG_GAMMA: return 5;
        case I_OV_BG: case I_OV_PICK: return 2;
        case I_OV_POS: return 3;
        default: return 0;
    }
}

static void opt_label(item_id_t id, int i, char* out, size_t n) {
    static const char* const refresh_names[3] = { "流畅（最快）", "柔和（不闪）", "清晰（换页闪一下）" };
    static const char* const clarity_names[TTF_RENDER_COUNT] = {
        "柔和（灰边多，最像旧版）", "标准", "锐利（默认）", "纯黑白（最实，流畅档固定用它）" };
    out[0] = 0;
    switch (id) {
        case I_CLOCK: snprintf(out, n, "%s", ajie_clock_style_name(i)); break;
        case I_TZ:
            if (i == 0) snprintf(out, n, "自动（跟随天气城市）");
            else ajie_tz_name(tz_at(i, NULL), out, (int)n);
            break;
        case I_HOMECARDS: snprintf(out, n, "%s", ajie_home_widget_name((aj_home_widget_t)i)); break;
        case I_HOMEW: snprintf(out, n, "%s", i == AJ_HOME_RECENT ? "仅在读卡（不加小组件）" : ajie_home_widget_name((aj_home_widget_t)i)); break;
        case I_SAVER: snprintf(out, n, "%s", ajie_saver_name((aj_saver_t)i)); break;
        case I_REFMODE: snprintf(out, n, "%s", refresh_names[i]); break;
        case I_TXTCLR: snprintf(out, n, "%s", clarity_names[i]); break;
        case I_SIZE: snprintf(out, n, "%d", 36 + i * 4); break;
        case I_AUTO:
            if (k_sleep_min[i]) snprintf(out, n, aj_tr("%d 分钟"), k_sleep_min[i]);
            else snprintf(out, n, "从不");
            break;
        case I_SLEEPMODE: snprintf(out, n, "%s", sleep_mode_label((app_sleep_mode_t)i)); break;
        case I_GOAL: snprintf(out, n, aj_tr("%d 分钟"), k_goals[i]); break;
        case I_FX_FOCUS: case I_FX_BREAK: case I_FX_DND: case I_FX_OFF: case I_FX_ON: ajie_fx_opt_label((aj_fx_opt_t)fx_of(id), i, out, (int)n); break;
        case I_TH_ICON: case I_TH_DECO: case I_TH_CLOCK: case I_TH_POEM: case I_TH_PACK: theme_label(id, i, out, n); break;
        case I_FR_MODE: {
            static const char* const m[3] = { "随机一张", "按顺序（每次休眠换下一张）", "固定（总是同一张）" };
            snprintf(out, n, "%s", m[i % 3]);
            break;
        }
        case I_FR_STYLE: snprintf(out, n, "%s", i == 1 ? "叠加日期和时间" : i == 2 ? "叠加仅日期" : "铺满屏幕"); break;
        case I_IMG_DITHER: snprintf(out, n, "%s", k_dither_names[i % 3]); break;
        case I_IMG_GAMMA: snprintf(out, n, "%s", k_gamma_names[i % 5]); break;
        case I_OV_BG: snprintf(out, n, "%s", i ? "纯白底（一张透明贴纸）" : "休眠前那一页（叠在书页上）"); break;
        case I_OV_POS: {
            static const char* const m[3] = { "居中", "右下角", "铺满屏幕" };
            snprintf(out, n, "%s", m[i % 3]);
            break;
        }
        case I_OV_PICK: snprintf(out, n, "%s", i ? "按顺序（每次休眠换下一张）" : "随机一张"); break;
        default: break;
    }
}

static int opt_current(item_id_t id) {
    int n = 0;
    switch (id) {
        case I_CLOCK: return ajie_prefs_clock_style();
        case I_TZ:
            if (ajie_prefs_tz_auto()) return 0;
            tz_at(0, &n);
            for (int i = 1; i < n; i++) if (tz_at(i, NULL) == ajie_prefs_tz_offset_min()) return i;
            return -1;
        case I_HOMEW: return ajie_prefs_home_widget();
        case I_HOMECARDS: return -1;  // 多选：由 pick_on() 判断 / multi-select: see pick_on()
        case I_SAVER: return ajie_prefs_saver();
        case I_TXTCLR: return ajie_prefs_text_clarity();
        case I_REFMODE: for (int i = 0; i < 3; i++) if (k_refresh_order[i] == ajie_prefs_refresh()) return i; return -1;
        case I_SIZE: return (app_settings_book_px() - 36) / 4;
        case I_AUTO: for (int i = 0; i < (int)sizeof(k_sleep_min); i++) if (k_sleep_min[i] == ajie_prefs_auto_sleep_min()) return i; return -1;
        case I_SLEEPMODE: return app_settings_sleep_mode();
        case I_GOAL: for (int i = 0; i < (int)sizeof(k_goals); i++) if (k_goals[i] == ajie_stats_goal_min()) return i; return -1;
        case I_FX_FOCUS: case I_FX_BREAK: case I_FX_DND: case I_FX_OFF: case I_FX_ON: return ajie_fx_opt_current((aj_fx_opt_t)fx_of(id));
        case I_FR_MODE: return ajie_prefs_frame_mode();
        case I_FR_STYLE: return ajie_prefs_frame_style();
        case I_IMG_DITHER: return ajie_prefs_img_dither();
        case I_IMG_GAMMA: return ajie_prefs_img_gamma();
        case I_OV_BG: return ajie_prefs_overlay_bg();
        case I_OV_POS: return ajie_prefs_overlay_pos();
        case I_OV_PICK: return ajie_prefs_overlay_pick();
        case I_TH_ICON: return ajie_prefs_icon_style();
        case I_TH_DECO: return ajie_prefs_deco();
        case I_TH_CLOCK: return ajie_prefs_clock_size();
        case I_TH_POEM: return ajie_prefs_poems();
        case I_TH_PACK: {
            if (!ajie_prefs_saver_pack()[0]) return 0;
            const int pn = ajie_guard_pack_count();
            for (int k = 0; k < pn; k++) if (!strcmp(ajie_guard_pack_name(k), ajie_prefs_saver_pack())) return k + 1;
            return -1;
        }
        default: return -1;
    }
}

static void opt_set(item_id_t id, int i) {
    switch (id) {
        case I_CLOCK: ajie_prefs_set_clock_style(i); break;
        case I_TZ:
            if (i == 0) ajie_prefs_set_tz_auto(true);
            else { ajie_prefs_set_tz_auto(false); ajie_prefs_set_tz_offset_min(tz_at(i, NULL)); }
            break;
        case I_HOMEW: ajie_prefs_set_home_widget(i); break;
        case I_HOMECARDS: ajie_prefs_toggle_home_card(i); break;
        case I_SAVER:
            ajie_prefs_set_saver((aj_saver_t)i);
            // 透明图片：文件夹里没图时提示放在哪。/ Transparent picture: say where to put pictures when the folder is empty.
            if (i == AJ_SAVER_OVERLAY && ajie_overlay_count() == 0) snprintf(s_toast, sizeof(s_toast), "透明 PNG 放进 TF 卡 .ajie/overlay");
            break;
        case I_REFMODE: ajie_prefs_set_refresh(k_refresh_order[i]); break;
        case I_TXTCLR: ajie_prefs_set_text_clarity(i); break;
        case I_SIZE: app_settings_set_book_px((uint8_t)(36 + i * 4)); break;
        case I_AUTO: ajie_prefs_set_auto_sleep(k_sleep_min[i]); break;
        case I_SLEEPMODE: app_settings_set_sleep_mode((app_sleep_mode_t)i); break;
        case I_GOAL: ajie_stats_set_goal_min(k_goals[i]); break;
        case I_FX_FOCUS: case I_FX_BREAK: case I_FX_DND: case I_FX_OFF: case I_FX_ON: ajie_fx_opt_set((aj_fx_opt_t)fx_of(id), i); break;
        case I_FR_MODE: ajie_prefs_set_frame_mode(i); break;
        case I_FR_STYLE: ajie_prefs_set_frame_style(i); break;
        case I_IMG_DITHER: ajie_prefs_set_img_dither(i); break;
        case I_IMG_GAMMA: ajie_prefs_set_img_gamma(i); break;
        case I_OV_BG: ajie_prefs_set_overlay_bg(i); break;
        case I_OV_POS: ajie_prefs_set_overlay_pos(i); break;
        case I_OV_PICK: ajie_prefs_set_overlay_pick(i); break;
        case I_TH_ICON: ajie_prefs_set_icon_style(i); break;
        case I_TH_DECO: ajie_prefs_set_deco(i); break;
        case I_TH_CLOCK: ajie_prefs_set_clock_size(i); break;
        case I_TH_POEM: ajie_prefs_set_poems(i); break;
        case I_TH_PACK: ajie_prefs_set_saver_pack(i == 0 ? "" : ajie_guard_pack_name(i - 1)); break;
        default: break;
    }
}

static const char* item_label(item_id_t id) {
    for (int g = 0; g < GROUPS; g++)
        for (int i = 0; i < k_groups[g].n; i++) if (k_groups[g].items[i].id == id) return k_groups[g].items[i].label;
    return "";
}

#define PICK_ROW 96
#define PICK_TOP (AJ_BODY_TOP + 14)
#define PICK_BOTTOM (AJ_H - 70)

/* 折叠：屏保、首页组件这类选项很多，常用的排前面，其余收在“更多”里点开。
 * Folding: savers and home widgets have many options; the common ones come first, the rest hide behind "More". */
static const uint8_t k_saver_main[] = { AJ_SAVER_COVER, AJ_SAVER_RESUME, AJ_SAVER_POEM, AJ_SAVER_TICKET, AJ_SAVER_FRAME, AJ_SAVER_OVERLAY };
static const uint8_t k_home_main[] = { AJ_HOME_RECENT, AJ_HOME_STATS, AJ_HOME_CALENDAR, AJ_HOME_POEM, AJ_HOME_WEATHER, AJ_HOME_TODO };
static bool s_pick_more;  ///< “更多”已展开 / "More" is expanded

static int fold_main(item_id_t id, const uint8_t** m) {
    switch (id) {
        case I_SAVER: *m = k_saver_main; return (int)sizeof(k_saver_main);
        case I_HOMEW: case I_HOMECARDS: *m = k_home_main; return (int)sizeof(k_home_main);
        default: *m = NULL; return 0;
    }
}
static bool in_main(const uint8_t* m, int mn, int i) { for (int j = 0; j < mn; j++) if (m[j] == i) return true; return false; }
// 显示行数：没有折叠 = 选项数；折叠 = 常用项 + “更多”行；展开 = 全部。/ Display rows: all options, or the common ones plus a "More" row, or all when expanded.
static int pick_rows(void) {
    const uint8_t* m;
    const int mn = fold_main(s_pick, &m), n = opt_count(s_pick);
    return (!mn || s_pick_more) ? n : mn + 1;
}
// 显示行 → 选项下标；-1 是“更多”行。/ Display row to option index; -1 is the "More" row.
static int row_opt(int row) {
    const uint8_t* m;
    const int mn = fold_main(s_pick, &m);
    if (!mn) return row;
    if (row < mn) return m[row];
    if (!s_pick_more) return -1;
    int k = mn;
    for (int i = 0; i < opt_count(s_pick); i++) {
        if (in_main(m, mn, i)) continue;
        if (k++ == row) return i;
    }
    return -1;
}
// 选项下标 → 显示行（没找到 -1）。/ Option index to display row (-1 when absent).
static int opt_row(int opt) {
    for (int r = 0; r < pick_rows(); r++) if (row_opt(r) == opt) return r;
    return -1;
}

static int pick_per_page(void) { return (PICK_BOTTOM - PICK_TOP) / PICK_ROW; }
static int pick_pages(void) { int n = pick_rows(), pp = pick_per_page(); return n ? (n + pp - 1) / pp : 1; }

static void pick_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, item_label(s_pick), true, NULL);
    memset(s_pick_hit, 0, sizeof(s_pick_hit));
    const int n = pick_rows(), pp = pick_per_page(), pages = pick_pages();
    if (s_pick_page >= pages) s_pick_page = pages - 1;
    s_pick_first = s_pick_page * pp;
    s_pick_n = n - s_pick_first < pp ? n - s_pick_first : pp;
    // 行高均摊到页底，最多 1.3 倍。/ Spread rows to the page bottom, at most 1.3x.
    int rh = s_pick_n ? (PICK_BOTTOM - PICK_TOP) / (pages > 1 ? pp : s_pick_n) : PICK_ROW;
    if (rh > PICK_ROW * 13 / 10) rh = PICK_ROW * 13 / 10;
    EpdRect card = { AJ_MARGIN, PICK_TOP, AJ_W - 2 * AJ_MARGIN, s_pick_n * rh };
    aj_card(fb, card);
    const int cur = opt_current(s_pick);
    for (int k = 0; k < s_pick_n; k++) {
        const int row = s_pick_first + k, ry = card.y + k * rh, cy = ry + rh / 2;
        const int i = row_opt(row);
        char label[48];
        if (i < 0) snprintf(label, sizeof(label), "更多选项…");
        else opt_label(s_pick, i, label, sizeof(label));
        const bool on = i < 0 ? false : s_pick == I_HOMECARDS ? (((ajie_prefs_home_cards() | (1u << ajie_prefs_home_widget())) >> i) & 1) != 0 : i == cur;
        if (on) aj_fill(fb, (EpdRect){ card.x + 3, ry + 3, card.width - 12, rh - 6 }, AJ_INK);
        aj_text_t(fb, card.x + 32, cy - AJ_PX_BODY / 2 - 3, AJ_PX_BODY, label, on, on ? 15 : AJ_T_INK, on ? 0 : 15);
        // 右侧方块单选标记。/ Square radio mark on the right.
        EpdRect box = { card.x + card.width - 6 - 24 - 36, cy - 18, 36, 36 };
        if (i < 0) aj_icon(fb, box.x, box.y - 2, AJ_ICON_CHEVRON, 40, AJ_INK, AJ_WHITE);  // “更多”行画箭头 / the "More" row shows a chevron
        else if (on) { aj_fill(fb, box, AJ_WHITE); aj_fill(fb, (EpdRect){ box.x + 9, box.y + 9, 18, 18 }, AJ_INK); }
        else aj_round_stroke(fb, box, 0, 3, AJ_INK);
        if (k < s_pick_n - 1 && !on && (s_pick == I_HOMECARDS || i + 1 != cur)) aj_fill(fb, (EpdRect){ card.x + 32, ry + rh - 1, card.width - 76, 2 }, AJ_LINE);
        if (k < 16) s_pick_hit[k] = (EpdRect){ card.x, ry, card.width, rh };
    }
    aj_dots(fb, AJ_W / 2, AJ_H - 46, pages, s_pick_page);
}

static void pick_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    // 进来时翻到当前选项所在的那页。/ Open on the page holding the current choice.
    const int cur = opt_current(s_pick);
    // 当前选的不在常用项里就直接展开，别让人找不到。/ Expand at once when the current choice is not a common one, so it is never hidden.
    s_pick_more = false;
    {
        const uint8_t* m;
        const int mn = fold_main(s_pick, &m);
        if (mn) {
            if (s_pick == I_HOMECARDS) {
                const uint32_t bits = ajie_prefs_home_cards() | (1u << ajie_prefs_home_widget());
                for (int w = 0; w < AJ_HOME_COUNT; w++) if (((bits >> w) & 1) && !in_main(m, mn, w)) s_pick_more = true;
            } else if (cur >= 0 && !in_main(m, mn, cur)) s_pick_more = true;
        }
    }
    const int crow = s_pick == I_HOMECARDS ? -1 : opt_row(cur);
    s_pick_page = crow > 0 ? crow / pick_per_page() : 0;
}

static void pick_exit(app_ctx_t* ctx) { (void)ctx; ui_menu_handle_set_enabled(true); }

static app_redraw_t pick_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int pages = pick_pages();
    if ((ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_L) && s_pick_page + 1 < pages) { s_pick_page++; return APP_REDRAW_PAGE; }
    if ((ev->type == UI_GESTURE_SWIPE_D) && s_pick_page > 0) { s_pick_page--; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R) {
        if (s_pick_page > 0) { s_pick_page--; return APP_REDRAW_PAGE; }
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) { ctx->request_return = true; return APP_REDRAW_NONE; }
    for (int k = 0; k < s_pick_n && k < 16; k++) {
        if (!ui_rect_hit(s_pick_hit[k], ev->x0, ev->y0) || !ui_rect_hit(s_pick_hit[k], ev->x, ev->y)) continue;
        const int oi = row_opt(s_pick_first + k);
        if (oi < 0) { s_pick_more = true; return APP_REDRAW_PAGE; }  // 点“更多”：展开 / tap "More": expand
        opt_set(s_pick, oi);
        if (s_pick == I_HOMECARDS) return APP_REDRAW_PAGE;  // 多选：留在本页 / multi-select: stay on this page
        // 选完回到设置页；刷新方式变了用整屏刷新回去。/ Back to settings; a refresh-mode change returns with a full refresh.
        if (s_pick == I_REFMODE || s_pick == I_TXTCLR || s_pick == I_TH_ICON || s_pick == I_TH_DECO) ctx->request_full = true;
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_optpick = {
    .title = "选项 Options",
    .detail = "AJie",
    .on_enter = pick_enter,
    .on_exit = pick_exit,
    .render = pick_render,
    .on_gesture = pick_gesture,
};

static bool confirm(item_id_t id) {
    if (s_confirm == id) { s_confirm = I_COUNT; return true; }
    s_confirm = id;
    return false;
}

// AJie：开关/取值/二次确认只改自己那一行，只重画并推这一行（自动波形：只有黑白变化走 DU 约 0.23 s），
// 不再整页 GL16/GC16（约 0.47 s 加整页渲染的闪动）。有提示条、或上一次提示条还在屏上时仍整页重画。
// AJie: a switch / value / confirm change touches only its own row, so repaint and push just that band
// (auto waveform: black/white-only changes use DU, ~0.23 s) instead of a whole-page GL16/GC16 (~0.47 s plus
// the flash). A toast, or a toast still on screen, still repaints the whole page.
static EpdRect s_area;

static app_redraw_t row_update(app_ctx_t* ctx, item_id_t id, item_id_t other, bool had_toast) {
    if (had_toast || s_toast[0] || id >= I_COUNT || !s_hit[id].height || ctx->fb == NULL) return APP_REDRAW_PAGE;
    EpdRect r = s_hit[id];
    if (other < I_COUNT && other != id && s_hit[other].height) r = ui_rect_union(r, s_hit[other]);
    settings_render(ctx, ctx->fb);
    // 整行带宽（含卡片右/下投影）。/ Full-width band (including the card's right/bottom shadow).
    int y0 = r.y > 6 ? r.y - 6 : 0, y1 = r.y + r.height + 10;
    if (y1 > AJ_H) y1 = AJ_H;
    s_area = (EpdRect){ 0, y0, AJ_W, y1 - y0 };
    return APP_REDRAW_AREA;
}

static EpdRect settings_area(app_ctx_t* ctx) { (void)ctx; return s_area; }

static app_redraw_t activate(app_ctx_t* ctx, item_id_t id) {
    const item_id_t prev_confirm = s_confirm;
    const bool had_toast = s_toast[0] != 0;
    if (id != s_confirm && s_confirm != I_COUNT) s_confirm = I_COUNT;
    s_toast[0] = 0;
    if (pickable(id)) {
        s_pick = id;
        ctx->request_app = &app_ajie_optpick;
        return APP_REDRAW_NONE;
    }
    switch (id) {
        case I_STYLE: ajie_prefs_cycle_style(); return APP_REDRAW_FULL;
        case I_CLOCK: ajie_prefs_cycle_clock_style(); break;
        case I_TZ: {
            // 自动 → 常用时区轮换 → 自动；完整列表在传书网页里选。/ Auto, then common zones, back to auto; the full list is on the web page.
            static const int16_t zones[] = { -480, -300, 0, 60, 120, 180, 330, 420, 480, 540, 600 };
            const int n = (int)(sizeof(zones) / sizeof(zones[0]));
            if (ajie_prefs_tz_auto()) { ajie_prefs_set_tz_auto(false); ajie_prefs_set_tz_offset_min(zones[0]); break; }
            int i = 0;
            while (i < n && zones[i] != ajie_prefs_tz_offset_min()) i++;
            if (i + 1 >= n) ajie_prefs_set_tz_auto(true);
            else ajie_prefs_set_tz_offset_min(zones[i + 1]);
            break;
        }
        case I_HOMEW: ajie_prefs_cycle_home_widget(); break;
        case I_DEVNAME: ajie_namekb_open(ctx, -2); return APP_REDRAW_NONE;
        case I_LANG:
            ajie_i18n_set_lang(ajie_i18n_lang() == AJ_LANG_EN ? AJ_LANG_ZH : AJ_LANG_EN);
            return APP_REDRAW_FULL;  // 整页文字都变，整页重画 / every label changes, repaint the page
        case I_UISIZE:
            ajie_i18n_set_ui_large(!ajie_i18n_ui_large());
            paginate();  // 行高变了，重排分页 / row height changed, repaginate
            if (s_page >= s_pages) s_page = s_pages - 1;
            return APP_REDRAW_FULL;
        case I_ONBOARD: ctx->request_app = &app_ajie_onboard; return APP_REDRAW_NONE;
        case I_SAVER: ajie_prefs_set_saver((aj_saver_t)((ajie_prefs_saver() + 1) % AJ_SAVER_COUNT)); break;
        case I_REFRESH: return APP_REDRAW_CLEAN;
        case I_REFMODE: ajie_prefs_set_refresh((ajie_prefs_refresh() + 2) % 3); return APP_REDRAW_FULL;
        case I_ANIM: ajie_prefs_set_open_anim(!ajie_prefs_open_anim()); break;
        case I_GOAL: ajie_stats_cycle_goal(); break;
        case I_ACHPOP: ajie_achievements_set_popup_enabled(!ajie_achievements_popup_enabled()); break;
        case I_KEYTURN: ajie_prefs_set_key_turn(!ajie_prefs_key_turn()); break;
        case I_PWRTURN: ajie_prefs_set_pwr_turn(!ajie_prefs_pwr_turn()); break;
        case I_PWRDBL: ajie_prefs_set_pwr_dbl(!ajie_prefs_pwr_dbl()); break;
        case I_IMG_LEVELS: ajie_prefs_set_img_levels(!ajie_prefs_img_levels()); break;
        case I_GENCOV: ajie_prefs_set_gen_cover(!ajie_prefs_gen_cover()); ajie_library_invalidate(); break;
        case I_NDAV: ajie_prefs_set_notes_dav(!ajie_prefs_notes_dav()); break;
        case I_NOTESX: {
            // 后台导出（含按设置的 WebDAV/Webhook 推送）；上一次的结果这次点开时显示。
            // Background export (with the configured WebDAV/webhook push); the previous result shows on the next tap.
            aj_notes_result_t r;
            char m[64];
            const int st = ajie_notes_job_state(&r, m, sizeof(m));
            if (st == 1) { snprintf(s_toast, sizeof(s_toast), "%s", aj_tr("正在导出笔记…")); break; }
            if (!ajie_notes_job_start(ajie_prefs_notes_dav() || ajie_prefs_notes_hook()[0])) { snprintf(s_toast, sizeof(s_toast), "%s", aj_tr("导出失败，稍后再试")); break; }
            snprintf(s_toast, sizeof(s_toast), "%s", aj_tr("已开始导出笔记，完成后在卡上 .ajie/notes"));
            break;
        }
        case I_DEGHOST: ajie_prefs_set_deghost(ajie_prefs_deghost() ? 0 : 1); display_set_deghost(ajie_prefs_deghost()); break;
        case I_NIGHT:
            // 极性翻了，整屏每个像素都变：只刷一行会留下半屏旧极性，必须整屏 GC16 一次到位。
            // The polarity flipped and every pixel changed; a row-only refresh would leave half the screen in the old polarity, so one whole-screen GC16.
            ajie_prefs_set_night(!ajie_prefs_night());
            display_set_invert(ajie_prefs_night());
            return APP_REDRAW_CLEAN;
        case I_FONT: ctx->request_app = &app_ajie_fonts; return APP_REDRAW_NONE;
        case I_SIZE: {
            int px = app_settings_book_px() + 4;
            app_settings_set_book_px((uint8_t)(px > 72 ? 36 : px));
            break;
        }
        case I_SHAKE: app_settings_set_book_shake(!app_settings_book_shake()); break;
        case I_AUTO: ajie_prefs_cycle_auto_sleep(); break;
        case I_SLEEPMODE: {
            app_sleep_mode_t m = app_settings_sleep_mode();
            m = m == APP_SLEEP_LIGHT ? APP_SLEEP_DEEP : m == APP_SLEEP_DEEP ? APP_SLEEP_OFF : APP_SLEEP_LIGHT;
            app_settings_set_sleep_mode(m);
            break;
        }
        case I_PICKUP: app_settings_set_pickup_wake(!app_settings_pickup_wake()); break;
        case I_LOWBAT: ajie_rel_set_lowbat_saver(!ajie_rel_lowbat_saver()); break;
        case I_SMART: ajie_prefs_set_smart_refresh(!ajie_prefs_smart_refresh()); break;
        case I_SETTLE: ajie_prefs_set_idle_settle(!ajie_prefs_idle_settle()); break;
        case I_GRAYCAL: ctx->request_app = &app_ajie_graycal; return APP_REDRAW_NONE;
        case I_TCATCH: ajie_prefs_set_touch_catch(!ajie_prefs_touch_catch()); break;
        case I_LEAN: ajie_prefs_set_lean(!ajie_prefs_lean()); break;
        case I_ADV: s_adv = true; s_page = 0; paginate(); return APP_REDRAW_PAGE;
        case I_NVS: ajie_rel_nvs_guard(); snprintf(s_toast, sizeof(s_toast), "已更新存储空间"); break;
        case I_NVSCLEAN: {
            const int n = ajie_rel_nvs_cleanup();
            snprintf(s_toast, sizeof(s_toast), aj_tr("已清理 %d 条旧记录"), n);
            break;
        }
        case I_UPDATE: ctx->request_app = &app_ajie_update; return APP_REDRAW_NONE;
        case I_DIAG: ctx->request_app = &app_ajie_safe; return APP_REDRAW_NONE;
        case I_SYSX: ctx->request_app = &app_ajie_sysx; return APP_REDRAW_NONE;
        case I_WIFI: app_transfer_open_wifi_setup(); ctx->request_app = &app_transfer; return APP_REDRAW_NONE;
        case I_TRANSFER: ctx->request_app = &app_ajie_transfer; return APP_REDRAW_NONE;
        case I_TIME: ajie_prefs_set_auto_time(!ajie_prefs_auto_time()); break;
        case I_WEREAD: ctx->request_app = &app_ajie_weread; return APP_REDRAW_NONE;
        case I_NETDIAG: ctx->request_app = &app_ajie_netdiag; return APP_REDRAW_NONE;
        case I_LOGOUT:
            if (!weread_logged_in()) { snprintf(s_toast, sizeof(s_toast), "微信读书未登录"); break; }
            if (confirm(id)) { weread_logout(); snprintf(s_toast, sizeof(s_toast), "已退出微信读书"); }
            break;
        case I_STATS: ctx->request_app = &app_ajie_stats; return APP_REDRAW_NONE;
        case I_STATS_RESET:
            if (confirm(id)) { ajie_stats_reset(); snprintf(s_toast, sizeof(s_toast), "阅读统计已清空"); }
            break;
        case I_STORAGE: ctx->request_app = &app_sd; return APP_REDRAW_NONE;
        case I_COVERS: snprintf(s_toast, sizeof(s_toast), aj_tr("已清理 %d 个封面缓存"), clear_covers()); break;
        case I_ABOUT: ctx->request_app = &app_ajie_about; return APP_REDRAW_NONE;
        case I_USERS: ajie_guard_open_users(ctx); return APP_REDRAW_NONE;
        case I_KIDMODE: ajie_guard_open_kid(ctx); return APP_REDRAW_NONE;
        case I_SECURITY: ajie_guard_open_security(ctx); return APP_REDRAW_NONE;
        case I_SELFTEST: ctx->request_app = app_selftest_page(); return APP_REDRAW_NONE;
        case I_RESET:
            if (confirm(id)) { ajie_prefs_reset(); snprintf(s_toast, sizeof(s_toast), "已恢复默认设置"); }
            break;
        default: return APP_REDRAW_NONE;
    }
    return row_update(ctx, id, prev_confirm, had_toast);
}

static app_redraw_t activate_tracked(app_ctx_t* ctx, item_id_t id) {
    const app_redraw_t r = activate(ctx, id);
    // 打开了子页：回来时留在当前（可能是高级）页。/ A sub-page was opened: coming back stays on this (maybe advanced) page.
    if (ctx->request_app != NULL) s_keep_adv = true;
    return r;
}

static void settings_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    // 从别处（首页、面板）进来看常用页；从子页回来留在原来的页。/ Entering from elsewhere shows the common page; returning from a sub-page keeps the page.
    if (!(s_keep_adv && esp_timer_get_time() - s_exit_us < 60 * 1000000LL)) s_adv = false;
    s_keep_adv = false;
    paginate();
    if (s_page >= s_pages) s_page = 0;
    s_confirm = I_COUNT;
    s_toast[0] = 0;
}

static void settings_exit(app_ctx_t* ctx) {
    (void)ctx;
    s_exit_us = esp_timer_get_time();
    ui_menu_handle_set_enabled(true);
}

static app_redraw_t settings_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type == UI_GESTURE_SWIPE_U && s_page + 1 < s_pages) { s_page++; s_confirm = I_COUNT; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_D && s_page > 0) { s_page--; s_confirm = I_COUNT; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_L && s_page + 1 < s_pages) { s_page++; s_confirm = I_COUNT; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R) {
        if (s_page > 0) { s_page--; return APP_REDRAW_PAGE; }
        if (s_adv) { s_adv = false; s_page = 0; paginate(); return APP_REDRAW_PAGE; }  // 高级页先回常用页 / advanced goes back to the common page first
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ui_rect_hit(aj_header_back_rect(), ev->x0, ev->y0)) {
        if (s_adv) { s_adv = false; s_page = 0; s_confirm = I_COUNT; paginate(); return APP_REDRAW_PAGE; }
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    for (int i = 0; i < I_COUNT; i++) {
        if (s_hit[i].height && ui_rect_hit(s_hit[i], ev->x0, ev->y0) && ui_rect_hit(s_hit[i], ev->x, ev->y))
            return activate_tracked(ctx, (item_id_t)i);
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t settings_key(app_ctx_t* ctx, int key) {
    (void)ctx;
    if (key == UI_KEY_1 && s_page > 0) { s_page--; return APP_REDRAW_PAGE; }
    if (key == UI_KEY_3 && s_page + 1 < s_pages) { s_page++; return APP_REDRAW_PAGE; }
    if (key == UI_KEY_2) return APP_REDRAW_CLEAN;
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_settings = {
    .title = "设置 Settings",
    .detail = "AJie",
    .enter_full = true,
    .owns_keys = true,
    .on_enter = settings_enter,
    .on_exit = settings_exit,
    .render = settings_render,
    .on_gesture = settings_gesture,
    .on_key = settings_key,
    .area_hint = settings_area,
};
