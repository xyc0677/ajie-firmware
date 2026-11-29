/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 下载字体：列出几款开源（OFL）中文 TTF，点一下用已保存的 Wi-Fi 下载到 TF 卡 fonts 文件夹，
 * 带进度和取消；每款有主链接和备用镜像，失败自动换下一个。下完出现在字体列表，点「使用」弹出
 * 「设为阅读字体 / 设为系统字体」（系统字体只收不超过 6 MB 的）。
 * 字体不编进固件（程序分区不够），只在用户点按时联网。
 *
 * AJie font downloads: a few open-source (OFL) Chinese TTFs; tap one to download it over the saved
 * Wi-Fi into the TF fonts folder, with progress and cancel. Each font has a primary link and mirrors,
 * tried in turn. Downloaded fonts show up in the font list; "use" asks whether to set the reading or
 * the system font (the system font takes files up to 6 MB only).
 * Fonts are not built into the firmware (no room in the app partition); networking only on taps.
 *
 * 冻结：只在用户点按时联网；离页时取消下载并关闭网络。
 * Frozen: Network only on user taps; leaving the page cancels the download and stops networking.
 */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "ajie_common.h"
#include "ajie_net.h"
#include "ajie_session.h"
#include "ajie_ui.h"
#include "app.h"
#include "app_transfer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_sd.h"
#include "settings.h"
#include "ttf_font.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_menu.h"

static const char* TAG = "ajie_fstore";

#define FONT_DIR "/sdcard/fonts"
#define MIRRORS 4

typedef struct {
    const char* name;   ///< 显示名 / Display name
    const char* style;  ///< 风格 / Style
    const char* file;   ///< 保存文件名（也是字体列表里的名字）/ Saved file name (also the font list name)
    uint32_t size;      ///< 字节 / Bytes
    const char* urls[MIRRORS];
} font_entry_t;

// 都是 glyf 轮廓的 TTF（本引擎不读 CFF/OTF），许可证均为 SIL OFL 1.1；来源见 README-AJie.md。
// All glyf-outline TTFs (the engine cannot read CFF/OTF), all under SIL OFL 1.1; sources in README-AJie.md.
// 国内访问 GitHub 慢，jsDelivr 放前面。/ GitHub is slow from mainland China, so jsDelivr goes first.
static const font_entry_t k_fonts[] = {
    { "霞鹜文楷 Lite", "楷体 · 适合正文", "霞鹜文楷Lite.ttf", 13949472u, {
        "https://cdn.jsdelivr.net/gh/lxgw/LxgwWenKai-Lite@v1.530/fonts/TTF/LXGWWenKaiLite-Regular.ttf",
        "https://fastly.jsdelivr.net/gh/lxgw/LxgwWenKai-Lite@v1.530/fonts/TTF/LXGWWenKaiLite-Regular.ttf",
        "https://github.com/lxgw/LxgwWenKai-Lite/releases/download/v1.530/LXGWWenKaiLite-Regular.ttf",
        "https://raw.githubusercontent.com/lxgw/LxgwWenKai-Lite/v1.530/fonts/TTF/LXGWWenKaiLite-Regular.ttf" } },
    { "朱雀仿宋", "仿宋 · 古籍气质", "朱雀仿宋.ttf", 8824084u, {
        "https://cdn.jsdelivr.net/npm/@fontpkg/zhuque-fangsong-technical-preview@0.212.0/ZhuqueFangsong-Regular.ttf",
        "https://fastly.jsdelivr.net/npm/@fontpkg/zhuque-fangsong-technical-preview@0.212.0/ZhuqueFangsong-Regular.ttf",
        "https://unpkg.com/@fontpkg/zhuque-fangsong-technical-preview@0.212.0/ZhuqueFangsong-Regular.ttf", NULL } },
    { "寒蝉端黑", "黑体 · 可调字重", "寒蝉端黑.ttf", 16320196u, {
        "https://cdn.jsdelivr.net/npm/@fontpkg/chill-duan-sans-vf@1.300.3/ChillDuanSansVF.ttf",
        "https://fastly.jsdelivr.net/npm/@fontpkg/chill-duan-sans-vf@1.300.3/ChillDuanSansVF.ttf",
        "https://unpkg.com/@fontpkg/chill-duan-sans-vf@1.300.3/ChillDuanSansVF.ttf", NULL } },
    { "得意黑", "斜体黑 · 适合标题", "得意黑.ttf", 2629764u, {
        "https://cdn.jsdelivr.net/npm/@fontpkg/smiley-sans@2.0.4/SmileySans-Oblique.ttf",
        "https://fastly.jsdelivr.net/npm/@fontpkg/smiley-sans@2.0.4/SmileySans-Oblique.ttf",
        "https://unpkg.com/@fontpkg/smiley-sans@2.0.4/SmileySans-Oblique.ttf", NULL } },
};
#define FONTS ((int)(sizeof(k_fonts) / sizeof(k_fonts[0])))

#define CARD_H 196
#define CARD_GAP 22

typedef enum { V_LIST, V_NO_WIFI, V_CONNECTING, V_DOWNLOAD } view_t;

static view_t s_view;
static int s_sel = -1;
static char s_msg[96];
static bool s_installed[FONTS];
static uint64_t s_free;
static volatile uint64_t s_done, s_total;
static volatile int s_mirror;
static volatile bool s_cancel, s_finished, s_quit;
static volatile esp_err_t s_result;
static volatile bool s_start;  ///< 主循环让工作任务开始下载 / Loop tells the worker to start
static bool s_net;             ///< 联网会话已开 / Network session open
static TaskHandle_t s_task;
static int s_drawn_pct;
static int64_t s_drawn_ms;
static EpdRect s_btn[FONTS];
static EpdRect s_main_btn;
static int s_choose = -1;  ///< 正在选用途的字体，-1 = 没弹窗 / Font whose use is being chosen, -1 = no sheet
static EpdRect s_pick_btn[3];  ///< 阅读 / 系统 / 取消 / Reading / system / cancel

static void font_path(int i, char* out, size_t n) { snprintf(out, n, FONT_DIR "/%s", k_fonts[i].file); }

static void refresh_installed(void) {
    struct stat st;
    for (int i = 0; i < FONTS; i++) {
        char p[TTF_FONT_PATH_MAX];
        font_path(i, p, sizeof(p));
        s_installed[i] = stat(p, &st) == 0 && st.st_size > 0;
    }
}

static bool is_current_in(int slot, int i) {
    char p[TTF_FONT_PATH_MAX];
    font_path(i, p, sizeof(p));
    return ttf_slot_ready(slot) && !ttf_slot_is_builtin(slot) && !strcmp(ttf_slot_path(slot), p);
}

// 两个槽都在用才算“使用中”。/ "In use" only when both slots use it.
static bool is_current(int i) {
    return is_current_in(TTF_SLOT_READ, i) && is_current_in(TTF_SLOT_SYS, i);
}

static bool fits_sys(int i) { return k_fonts[i].size <= TTF_SYS_MAX_BYTES; }

static void fmt_mb(char* out, size_t n, uint64_t bytes) {
    snprintf(out, n, "%u.%u MB", (unsigned)(bytes / (1024 * 1024)), (unsigned)(bytes % (1024 * 1024) * 10 / (1024 * 1024)));
}

/* ---- 工作任务 / Worker ---- */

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
        int i = s_sel;
        char p[TTF_FONT_PATH_MAX];
        font_path(i, p, sizeof(p));
        mkdir(FONT_DIR, 0775);
        esp_err_t err = ESP_FAIL;
        for (int m = 0; m < MIRRORS && k_fonts[i].urls[m] && !s_cancel; m++) {
            s_mirror = m;
            s_done = 0;
            err = ajie_https_download(k_fonts[i].urls[m], p, s_free, on_progress, NULL);
            // 成功、取消、空间不够都不必再换镜像。/ No point trying another mirror after success, cancel or no space.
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

/* ---- 绘制 / Drawing ---- */

static EpdRect card_rect(int i) {
    return (EpdRect){ AJ_MARGIN, AJ_BODY_TOP + 10 + i * (CARD_H + CARD_GAP), AJ_W - 2 * AJ_MARGIN, CARD_H };
}

static void render_list(uint8_t* fb) {
    for (int i = 0; i < FONTS; i++) {
        EpdRect c = card_rect(i);
        aj_card(fb, c);
        const int tx = c.x + 28;
        aj_text_t(fb, tx, c.y + 26, AJ_PX_H2, k_fonts[i].name, true, AJ_T_INK, 15);
        aj_text_t(fb, tx, c.y + 88, AJ_PX_SMALL, k_fonts[i].style, false, AJ_T_INK, 15);
        char line[48], mb[16];
        fmt_mb(mb, sizeof(mb), k_fonts[i].size);
        snprintf(line, sizeof(line), "%s · OFL 开源", mb);
        aj_text_t(fb, tx, c.y + 134, AJ_PX_TINY, line, false, AJ_T_INK, 15);
        EpdRect b = { c.x + c.width - 28 - 170, c.y + (CARD_H - 84) / 2, 170, 84 };
        bool cur = s_installed[i] && is_current(i);
        const char* label = !s_installed[i] ? "下载" : cur ? "使用中" : "使用";
        aj_button(fb, b, label, !cur);
        s_btn[i] = b;
    }
    int y = card_rect(FONTS - 1).y + CARD_H + 36;
    if (s_msg[0]) aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_SMALL, s_msg, true, AJ_T_INK, 15);
    else aj_text_center_t(fb, AJ_W / 2, y, AJ_PX_TINY, "下载到 TF 卡 fonts 文件夹", false, AJ_T_INK, 15);
}

// 「使用」弹窗：设为阅读字体 / 设为系统字体 / 取消。/ The "use" sheet: reading font / system font / cancel.
static void render_choose(uint8_t* fb) {
    const int i = s_choose;
    const int h = 520;
    EpdRect c = { AJ_MARGIN, (AJ_H - h) / 2, AJ_W - 2 * AJ_MARGIN, h };
    aj_card(fb, c);
    aj_text_center_t(fb, AJ_W / 2, c.y + 34, AJ_PX_H2, k_fonts[i].name, true, AJ_T_INK, 15);
    const bool sys_ok = fits_sys(i);
    aj_text_center_t(fb, AJ_W / 2, c.y + 94, AJ_PX_TINY,
                     sys_ok ? "选择用途" : "超过 6 MB，只能当阅读字体", false, AJ_T_INK, 15);
    const int bx = c.x + 40, bw = c.width - 80 - 6, bh = 92;
    const bool rd = is_current_in(TTF_SLOT_READ, i), sy = is_current_in(TTF_SLOT_SYS, i);
    s_pick_btn[0] = (EpdRect){ bx, c.y + 150, bw, bh };
    s_pick_btn[1] = (EpdRect){ bx, c.y + 150 + bh + 24, bw, bh };
    s_pick_btn[2] = (EpdRect){ bx, c.y + 150 + 2 * (bh + 24), bw, bh };
    aj_button(fb, s_pick_btn[0], rd ? "已是阅读字体" : "设为阅读字体", !rd);
    aj_button(fb, s_pick_btn[1], sy ? "已是系统字体" : "设为系统字体", !sy && sys_ok);
    aj_button(fb, s_pick_btn[2], "取消", false);
}

static void center_note(uint8_t* fb, aj_icon_t icon, const char* title, const char* sub) {
    const int cy = AJ_H / 2 - 220;
    aj_icon(fb, (AJ_W - 64) / 2, cy, icon, 64, AJ_INK, AJ_WHITE);
    aj_text_center_t(fb, AJ_W / 2, cy + 96, AJ_PX_H2, title, true, AJ_T_INK, 15);
    if (sub) aj_text_center_t(fb, AJ_W / 2, cy + 156, AJ_PX_SMALL, sub, false, AJ_T_INK, 15);
}

static void render_download(uint8_t* fb) {
    const font_entry_t* f = &k_fonts[s_sel];
    char sub[64] = "";
    if (s_view == V_CONNECTING) {
        center_note(fb, AJ_ICON_WIFI, "正在连接 Wi-Fi", f->name);
    } else {
        snprintf(sub, sizeof(sub), "线路 %d", s_mirror + 1);
        center_note(fb, AJ_ICON_FONT, f->name, sub);
        uint64_t total = s_total ? s_total : f->size;
        uint64_t done = s_done;
        int pct = total ? (int)(done * 100 / total) : 0;
        if (pct > 100) pct = 100;
        const int y = AJ_H / 2 + 30;
        aj_progress(fb, (EpdRect){ AJ_MARGIN + 40, y, AJ_W - 2 * AJ_MARGIN - 80, 12 }, pct, AJ_LINE);
        char a[16], b[16], t[72];
        fmt_mb(a, sizeof(a), done);
        fmt_mb(b, sizeof(b), total);
        snprintf(t, sizeof(t), "%s / %s（%d%%）", a, b, pct);
        aj_text_center_t(fb, AJ_W / 2, y + 44, AJ_PX_SMALL, t, false, AJ_T_INK, 15);
        s_drawn_pct = pct;
    }
    s_main_btn = (EpdRect){ AJ_MARGIN, AJ_H - 190, AJ_W - 2 * AJ_MARGIN, 92 };
    aj_button(fb, s_main_btn, s_cancel ? "正在取消…" : "取消", false);
}

static void store_render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    aj_status_bar(fb, true);
    aj_header(fb, "下载字体", true, NULL);
    memset(s_btn, 0, sizeof(s_btn));
    s_main_btn = (EpdRect){ 0 };
    switch (s_view) {
        case V_LIST:
            render_list(fb);
            if (s_choose >= 0) render_choose(fb);
            break;
        case V_NO_WIFI:
            center_note(fb, AJ_ICON_WIFI, "还没有连过 Wi-Fi", "先在「传书」里选择网络并输入密码");
            s_main_btn = (EpdRect){ AJ_MARGIN, AJ_H / 2 + 60, AJ_W - 2 * AJ_MARGIN, 92 };
            aj_button(fb, s_main_btn, "去连接 Wi-Fi", true);
            break;
        case V_CONNECTING:
        case V_DOWNLOAD: render_download(fb); break;
    }
}

/* ---- 生命周期 / Lifecycle ---- */

static void stop_all(void) {
    s_quit = true;
    s_cancel = true;
    s_start = false;
    // 等工作任务收尾（最多 20 秒，一次请求的超时）再断网。/ Wait for the worker (up to 20 s) before disconnecting.
    for (int i = 0; i < 200 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (s_net) ajie_session_end();
    s_net = false;
}

static void store_enter(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(false);
    s_view = V_LIST;
    s_msg[0] = 0;
    s_cancel = false;
    s_quit = false;
    s_finished = false;
    s_start = false;
    s_choose = -1;
    refresh_installed();
}

static void store_exit(app_ctx_t* ctx) {
    (void)ctx;
    ui_menu_handle_set_enabled(true);
    stop_all();
}

static void store_media_lost(app_ctx_t* ctx) {
    (void)ctx;
    stop_all();
    s_view = V_LIST;
    s_choose = -1;
    snprintf(s_msg, sizeof(s_msg), "TF 卡不可用");
}

static void begin_download(int i) {
    read_pico_sd_info_t sd = {0};
    read_pico_sd_get_info(&sd);
    if (!sd.mounted) { snprintf(s_msg, sizeof(s_msg), "没有 TF 卡，字体要存在卡上"); return; }
    if (sd.free_bytes < (uint64_t)k_fonts[i].size + 1024u * 1024u) {
        char mb[16];
        fmt_mb(mb, sizeof(mb), k_fonts[i].size);
        snprintf(s_msg, sizeof(s_msg), "TF 卡空间不足，需要 %s", mb);
        return;
    }
    s_free = sd.free_bytes;
    s_sel = i;
    s_msg[0] = 0;
    s_cancel = false;
    s_finished = false;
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

static app_redraw_t store_tick(app_ctx_t* ctx) {
    if (s_view == V_CONNECTING) {
        aj_net_state_t n = ajie_session_poll();
        if (n == AJ_NET_FAILED) {
            ajie_session_end();
            s_net = false;
            s_view = V_LIST;
            snprintf(s_msg, sizeof(s_msg), "Wi-Fi 连接失败，稍后再试");
            return APP_REDRAW_PAGE;
        }
        if (s_cancel) {
            ajie_session_end();
            s_net = false;
            s_view = V_LIST;
            snprintf(s_msg, sizeof(s_msg), "已取消下载");
            return APP_REDRAW_PAGE;
        }
        if (n != AJ_NET_READY) return APP_REDRAW_NONE;
        // 工作任务等 Wi-Fi 起来再建，Wi-Fi 初始化要一大块内部内存。/ Create the worker after Wi-Fi is up; Wi-Fi init needs internal RAM.
        if (!s_task && xTaskCreatePinnedToCore(worker, "fontdl", 10240, NULL, 4, &s_task, 1) != pdPASS) {
            s_task = NULL;
            s_view = V_LIST;
            snprintf(s_msg, sizeof(s_msg), "内存不足，无法下载");
            return APP_REDRAW_PAGE;
        }
        s_start = true;
        s_view = V_DOWNLOAD;
        s_drawn_ms = ctx->now_ms;
        return APP_REDRAW_PAGE;
    }
    if (s_view != V_DOWNLOAD) return APP_REDRAW_NONE;
    if (s_finished) {
        s_finished = false;
        esp_err_t err = s_result;
        refresh_installed();
        ttf_font_scan();
        if (err == ESP_OK) snprintf(s_msg, sizeof(s_msg), "已下载「%s」，点「使用」选阅读或系统字体", k_fonts[s_sel].name);
        else if (err == ESP_ERR_INVALID_STATE) snprintf(s_msg, sizeof(s_msg), "已取消下载");
        else if (err == ESP_ERR_NO_MEM) snprintf(s_msg, sizeof(s_msg), "TF 卡空间不足或写入失败");
        else snprintf(s_msg, sizeof(s_msg), "下载失败，换了几条线路都不行");
        s_cancel = false;
        s_view = V_LIST;
        return APP_REDRAW_FULL;
    }
    // 墨水屏刷新慢，每次推屏约 0.4 s 还会拖慢下载：进度每变 5% 且隔 4 秒才重画。
    // E-ink is slow and every push (about 0.4 s) also slows the download: redraw on 5% steps at most every 4 s.
    uint64_t total = s_total ? s_total : k_fonts[s_sel].size;
    int pct = total ? (int)(s_done * 100 / total) : 0;
    if (pct - s_drawn_pct >= 5 && ctx->now_ms - s_drawn_ms >= 4000 && !(ctx->touch && ctx->touch->touched)) {
        s_drawn_ms = ctx->now_ms;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static app_redraw_t use_font(int i, int slot) {
    char p[TTF_FONT_PATH_MAX];
    font_path(i, p, sizeof(p));
    // 打不开时引擎会回到原来的字体，设置只在成功后写。/ On failure the engine returns to the old font; settings save only on success.
    esp_err_t err = ttf_slot_select(slot, p);
    if (err == ESP_ERR_INVALID_SIZE) {
        snprintf(s_msg, sizeof(s_msg), "超过 6 MB，不适合当系统字体");
        return APP_REDRAW_PAGE;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "font %s: %s", p, esp_err_to_name(err));
        snprintf(s_msg, sizeof(s_msg), "这个字体打不开，可删掉重新下载");
        return APP_REDRAW_FULL;
    }
    snprintf(s_msg, sizeof(s_msg), slot == TTF_SLOT_SYS ? "已设为系统字体" : "已设为阅读字体");
    return APP_REDRAW_FULL;
}

static app_redraw_t choose_gesture(uint16_t x, uint16_t y) {
    const int i = s_choose;
    if (ui_rect_hit(s_pick_btn[0], x, y)) {
        s_choose = -1;
        if (is_current_in(TTF_SLOT_READ, i)) return APP_REDRAW_PAGE;
        return use_font(i, TTF_SLOT_READ);
    }
    if (ui_rect_hit(s_pick_btn[1], x, y)) {
        if (!fits_sys(i)) { s_choose = -1; snprintf(s_msg, sizeof(s_msg), "超过 6 MB，不适合当系统字体"); return APP_REDRAW_PAGE; }
        s_choose = -1;
        if (is_current_in(TTF_SLOT_SYS, i)) return APP_REDRAW_PAGE;
        return use_font(i, TTF_SLOT_SYS);
    }
    // 取消或点到弹窗外都收起。/ Cancel or a tap outside closes the sheet.
    s_choose = -1;
    return APP_REDRAW_PAGE;
}

static app_redraw_t store_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    const uint16_t x = ev->x0, y = ev->y0;
    const bool busy = s_view == V_CONNECTING || s_view == V_DOWNLOAD;
    if (s_view == V_LIST && s_choose >= 0) return choose_gesture(x, y);
    if (ui_rect_hit(aj_header_back_rect(), x, y)) {
        if (busy) { s_cancel = true; return APP_REDRAW_PAGE; }
        if (s_view == V_NO_WIFI) { s_view = V_LIST; return APP_REDRAW_PAGE; }
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    if (busy) {
        if (s_main_btn.height && ui_rect_hit(s_main_btn, x, y) && !s_cancel) { s_cancel = true; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (s_view == V_NO_WIFI) {
        if (s_main_btn.height && ui_rect_hit(s_main_btn, x, y)) {
            app_transfer_open_wifi_setup();
            ctx->request_app = &app_transfer;
        }
        return APP_REDRAW_NONE;
    }
    for (int i = 0; i < FONTS; i++) {
        if (!ui_rect_hit(card_rect(i), x, y)) continue;
        if (!s_installed[i]) { begin_download(i); return APP_REDRAW_PAGE; }
        if (is_current(i)) return APP_REDRAW_NONE;
        s_choose = i;
        s_msg[0] = 0;
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

const app_desc_t app_ajie_fontstore = {
    .title = "下载字体 Font Store",
    .detail = "AJie",
    .enter_full = true,
    .blocks_idle_sleep = true,
    .on_enter = store_enter,
    .on_exit = store_exit,
    .on_media_lost = store_media_lost,
    .render = store_render,
    .on_gesture = store_gesture,
    .on_tick = store_tick,
};
