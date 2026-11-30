/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 事件循环。只做和页面无关的事：读触摸并去抖、三个实体键与菜单把手的路由、切页
 * 时调 on_exit/on_enter、按回调返回值决定怎么刷屏、电源键锁屏、无操作 2 分钟走
 * 同一锁屏、SD 卡上的字体延迟加载。页面自己的状态和刷新节奏都在 main/apps/ 各自的文件里。
 *
 * Event loop for page-agnostic work: touch debounce, the three keys and
 * the menu handle, on_exit/on_enter, present, lock, the same lock after
 * 2 minutes idle, delayed SD font load.
 * Page state and refresh cadence stay in main/apps/; gesture recognition is shared.
 *
 * 冻结：主循环只产出手势、不解释含义；只有 owns_keys 页可接管三键，
 * 且必须提供强刷和 request_menu 入口；把手仍按下即触发。
 * 接管页可选长按键回调，保留按下行为；同键单指500ms仅触发一次，中断取消。
 * Frozen: Produce gestures without interpreting page actions. KEY2 full refresh
 * and KEY3 menu are global unless owns_keys provides its own refresh/menu exits.
 * Owners may opt into a single 500ms same-key hold callback after the press action; interruptions cancel it.
 * The menu handle still fires on press.
 * 冻结：返回消费最近切页来源，恢复原页及菜单位置，不跳固定首页。
 * Frozen: Return consumes the latest page origin, restoring its page and menu position.
 */

#include "app_loop.h"

#include <string.h>

#include "ajie_achievements.h"
#include "ajie_library.h"
#include "ajie_perf.h"
#include "ajie_prefs.h"
#include "ajie_reader_extras.h"
#include "ajie_time.h"
#include "ajie_alarm.h"
#include "ajie_reliability.h"
#include "ajie_stats.h"
#include "ajie_debug_console.h"
#include "ajie_touch_catch.h"
#include "ajie_guard.h"
#include "ajie_sysx.h"
#include "app_registry.h"

extern const app_desc_t app_book;
// AJie 乐谱：看谱时和阅读器一样接管三键翻页。/ AJie scores: take the keys to turn pages while viewing, like the reader.
extern const app_desc_t app_ajie_score;
bool app_ajie_score_wants_keys(void);
extern const app_desc_t app_ajie_alert, app_ajie_transfer, app_transfer;
#include "continuous_du.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_board.h"
#include "read_pico_pmu.h"
#include "read_pico_sd.h"
#include "settings.h"
#include "sleep.h"
#include "ttf_font.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ui_gesture.h"

#define TAG "app_loop"

// 触摸芯片报点率远高于屏幕，主循环空转一轮只等这么久。
// Touch reports far faster than the panel; idle this long per loop.
#define LOOP_TICK_MS 5
// SD 卡插上或者刚挂好时，隔一会儿再试一次存在设置里的字体。
// Retry the saved SD font shortly after a card appears or mounts.
#define FONT_RETRY_INTERVAL_MS 3000
#define MEDIA_POLL_INTERVAL_MS 500
// AJie（A12）：距上次触摸至少这么久、且两次定时推屏间隔至少这么久，才在定时刷新后提前断轨。
// AJie (A12): drop the rails early after a timed refresh only this long after the last touch and when timed pushes are this sparse.
#define RAILS_QUIET_TOUCH_MS 8000
#define RAILS_SPARSE_TICK_MS 10000
// AJie 边缘手势：顶边带内按下往下滑开面板，底边带内按下往上滑回桌面。
// 按键条（y >= UI_KEY_AREA_TOP）不算底边带，按键仍按下即触发。
// AJie edge gestures: press in the top band and slide down for the panel; press in the bottom
// band and slide up for home. The key strip (y >= UI_KEY_AREA_TOP) is not part of the bottom band.
#define EDGE_TOP_BAND 56
#define EDGE_BOTTOM_BAND_Y (UI_LOCK_HEIGHT - 72)
#define EDGE_MIN_TRAVEL 160
enum { EDGE_NONE = 0, EDGE_TOP, EDGE_BOTTOM };

#define PK_DOUBLE_MS 1500
#define PK_GAP_MS 260   // 真正的双击间隔；再长就当作连着翻两页 / a real double click; longer gaps are two separate next-page turns
static int s_pk_count;
static int64_t s_pk_deadline;
static int64_t s_lock_ignore_until_ms;
static int64_t s_last_present_ms;   // 最近一次推屏（静置整理用）/ last push (for idle settle)
static bool s_settle_armed;         // 本次静止期是否还没整理过 / not yet settled in this still period
#define IDLE_SETTLE_MS 45000
#define IDLE_SETTLE_GHOST_MILLI 600

/* ---- AJie 触摸中断（审计 B1）/ AJie touch interrupt (audit B1) ----
 * 默认关（APP_LOOP_TOUCH_IRQ=0）：行为与以前完全一样，每 5 ms 无条件读一次 CST836U。
 * 打开后：GPIO43（CST836U INT，开漏低有效）下降沿 → ISR 给一个二值信号量；主循环
 *   - 手指按着、长按计时中、边缘手势中、菜单反馈待整理、或当前页有 on_tick 时仍按 5 ms 节拍（游戏、计时器不受影响）；
 *   - 否则最多睡 IDLE_WAIT_MS（50 ms，PMU 200 ms、媒体 500 ms 轮询都在它之内），被触摸中断立即唤醒；
 *   - 没按着且 INT 没拉低、也没收到中断时跳过 I2C 读（每 IDLE_POLL_MS 仍兜底读一次，防 INT 丢沿）。
 * 收益：空闲页 I2C 事务从 200 次/秒降到约 10 次/秒；按下到第一次读点最多省 5 ms。
 * 真机验证见 docs/DISPLAY-NOTES.md §8（INT 在按住期间是持续低电平还是每帧脉冲；滑动/长按/双指是否完整）。
 * Off by default (APP_LOOP_TOUCH_IRQ=0): unchanged, an unconditional CST836U read every 5 ms. When on, a GPIO43
 * falling edge gives a binary semaphore from the ISR; the loop keeps the 5 ms cadence while touching, timing a
 * hold, tracking an edge gesture, settling menu feedback, or when the page has on_tick; otherwise it sleeps up to
 * IDLE_WAIT_MS and wakes at once on a touch edge, skipping the I2C read unless INT is low, an edge arrived, or the
 * IDLE_POLL_MS safety poll is due. */
#ifndef APP_LOOP_TOUCH_IRQ
#define APP_LOOP_TOUCH_IRQ 0
#endif
// AJie 验证用：记录 IOE_INT（PMU 事件线）电平变化，确认按键事件会拉低它，才能用它门控 PMU 轮询。
// AJie probe: log IOE_INT (PMU event line) level changes to confirm key events pull it low before gating PMU polling on it.
#ifndef APP_LOOP_PMU_INT_PROBE
#define APP_LOOP_PMU_INT_PROBE 1
#endif
#if APP_LOOP_PMU_INT_PROBE
#include "driver/gpio.h"
#endif
// 门控（默认关）：打开后 PMU 只在 IOE_INT 拉低、或距上次读满 250 ms（兜底）时才读。打开前必须先用探针日志确认按键事件会拉低 INT。
// Gate (off by default): when on, the PMU is read only while IOE_INT is low or 250 ms after the last read (safety net). Confirm
// with the probe log that key events pull INT low before turning this on.
#ifndef APP_LOOP_PMU_INT_GATE
#define APP_LOOP_PMU_INT_GATE 0
#endif
// 一次性堆探针（量内部 RAM 谁占的）：开机 25 s 后打印空闲/最大块/各任务栈余量并转储内部堆块。量完关掉。
// One-shot heap probe (who holds internal RAM): 25 s after boot print free/largest, task stack headroom and dump internal heap blocks.
#ifndef APP_LOOP_HEAP_PROBE
#define APP_LOOP_HEAP_PROBE 0
#endif
#define PMU_GATE_SAFETY_MS 250
#if APP_LOOP_PMU_INT_GATE
#define PMU_POLL_DUE(elapsed, every) \
    ((elapsed) >= PMU_GATE_SAFETY_MS || ((elapsed) >= (every) && gpio_get_level((gpio_num_t)READ_PICO_IOE_INT_GPIO) == 0))
#define PMU_GATE_CLEAR() read_pico_clear_ioe_int()
#else
#define PMU_POLL_DUE(elapsed, every) ((elapsed) >= (every))
#define PMU_GATE_CLEAR() ((void)0)
#endif
#define IDLE_WAIT_MS 50
#define IDLE_POLL_MS 100

#if APP_LOOP_TOUCH_IRQ
#include "driver/gpio.h"
#include "esp_attr.h"
#include "freertos/semphr.h"

static SemaphoreHandle_t s_touch_sem;
static volatile bool s_touch_edge;

static void IRAM_ATTR touch_isr(void* arg) {
    (void)arg;
    s_touch_edge = true;
    BaseType_t woken = pdFALSE;
    if (s_touch_sem != NULL) xSemaphoreGiveFromISR(s_touch_sem, &woken);
    if (woken) portYIELD_FROM_ISR();
}

static bool touch_irq_init(cst836u_handle_t tp) {
    const gpio_num_t pin = cst836u_int_gpio(tp);
    if (pin == GPIO_NUM_NC) return false;
    s_touch_sem = xSemaphoreCreateBinary();
    if (s_touch_sem == NULL) return false;
    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return false;
    if (gpio_set_intr_type(pin, GPIO_INTR_NEGEDGE) != ESP_OK) return false;
    if (gpio_isr_handler_add(pin, touch_isr, NULL) != ESP_OK) return false;
    ESP_LOGI(TAG, "touch INT on GPIO%d drives the loop", (int)pin);
    return true;
}
#endif

#if APP_LOOP_TOUCH_IRQ
static bool s_touch_irq_on;
#endif
static int64_t s_last_touch_read_ms;

// 这一轮要不要读触摸芯片。/ Whether to read the touch chip this round.
static bool touch_read_due(cst836u_handle_t tp, bool touching, int64_t now_ms) {
#if APP_LOOP_TOUCH_IRQ
    if (!s_touch_irq_on || touching || s_touch_edge || cst836u_int_asserted(tp) ||
        now_ms - s_last_touch_read_ms >= IDLE_POLL_MS) {
        s_touch_edge = false;
        s_last_touch_read_ms = now_ms;
        return true;
    }
    return false;
#else
    (void)tp;
    (void)touching;
    s_last_touch_read_ms = now_ms;
    return true;
#endif
}

// 一轮结束：忙时 5 ms 节拍，闲时等触摸中断或最多 IDLE_WAIT_MS（不越过 HV 轨断电时刻）。
// End of a round: 5 ms cadence while busy; when idle wait for the touch edge or at most IDLE_WAIT_MS
// (never past the HV-rail power-off deadline).
static void loop_wait(const app_ctx_t* ctx, const app_desc_t* current, bool busy) {
#if APP_LOOP_TOUCH_IRQ
    if (s_touch_irq_on && !busy && current->on_tick == NULL) {
        int64_t wait = IDLE_WAIT_MS;
        const int64_t rails = display_rails_deadline_ms();
        if (rails != 0 && rails - ctx->now_ms < wait) wait = rails - ctx->now_ms;
        if (wait < LOOP_TICK_MS) wait = LOOP_TICK_MS;
        xSemaphoreTake(s_touch_sem, pdMS_TO_TICKS(wait));
        return;
    }
#endif
    (void)ctx;
    (void)current;
    (void)busy;
    vTaskDelay(pdMS_TO_TICKS(LOOP_TICK_MS));
}

void app_lock_ignore_for(int64_t ms) {
    s_lock_ignore_until_ms = esp_timer_get_time() / 1000 + ms;
}

/* ---- AJie 刷新档位（重定义，见 docs/DISPLAY-NOTES.md §7）/ AJie refresh profiles (redefined, see §7) ----
 * 原则：每次交互屏幕只变一次——不再“DU 先上屏、停手 1 秒后 GL16 再整理”（那会让字先糊后清、变两次）。
 *   清晰（0）：页面级刷新（切页、整页重画）一律 GC16（闪一下，最干净）；页内局部刷新用自动波形。
 *   柔和（1）：页面级 GL16（不闪）；累计残影 ≥ 8 屏时，下一次页面级刷新用 GC16 清一次。
 *   流畅（2）：界面字按纯黑白出字，页面级与局部都用自动波形——变化只有黑白时 DU（约 220 ms），
 *              有灰（封面、灰线）时 GL16（约 410 ms）；累计残影 ≥ 6 屏时下一次页面级刷新用 GC16。
 * 局部刷新（APP_REDRAW_AREA）三档都走自动波形：有灰就 GL16，不再用 DU 把灰推成黑白后留在屏上。
 * Rule: the panel changes once per interaction; no more "DU now, GL16 settle a second later" (text went soft
 * then sharp, two changes).
 *   Crisp (0): page-level presents (page switches, full redraws) are GC16 (one flash, cleanest); in-page areas auto.
 *   Soft (1): page-level GL16 (no flash); once ghost reaches 8 screens the next page-level present is GC16.
 *   Smooth (2): UI text renders binary; page-level and areas use the auto waveform: DU (~220 ms) when only
 *     black/white changed, GL16 (~410 ms) when grays (covers, gray rules) changed; GC16 at 6 screens of ghost.
 * Area presents (APP_REDRAW_AREA) use the auto waveform in every profile: grays get GL16 instead of being
 * left thresholded by DU. */
#define PROFILE_CRISP 0
#define PROFILE_SOFT 1
#define PROFILE_SMOOTH 2
static const int k_cleanup_milli[3] = { 2000, 3000, 2500 };

// 夜间模式：黑底 GL16 会整块抖动、一块块闪，所以界面字和页面刷新一律纯黑白 DU。/ Night mode: GL16 on a black ground flashes block by block, so UI text and page pushes are pure black-and-white DU.
static bool smooth_mode(void) { return ajie_prefs_refresh() == PROFILE_SMOOTH || ajie_prefs_night(); }

// 界面字按“文字清晰度”出字，流畅档固定纯黑白（DU 一步到位，fb 与屏上一致）。阅读槽只在设置变化时跟随，
// 阅读器可以临时改它（例如翻页的“清晰文字”用 BW）。每次呈现前调用，没变化时是空操作。
// UI text follows "text clarity"; Smooth forces binary (exact in one DU; fb matches the panel). The reading slot
// follows only when the setting changes, so the reader may override it temporarily (e.g. BW for crisp turns).
// Called before every present; a no-op when nothing changed.
static int s_applied_clarity = -1;
static void sync_text_mode(void) {
    const int clarity = ajie_prefs_text_clarity();
    ttf_set_render_mode(TTF_SLOT_SYS, smooth_mode() ? TTF_RENDER_BW : (ttf_render_mode_t)clarity);
    if (clarity != s_applied_clarity) {
        s_applied_clarity = clarity;
        ttf_set_render_mode(TTF_SLOT_READ, (ttf_render_mode_t)clarity);
    }
}

// AJie（A14）：渲染前后打点，推屏耗时由 display.c 记录并配对。/ AJie (A14): time render(); display.c times the push and pairs them.
static void render_timed(app_ctx_t* ctx, const app_desc_t* app) {
    if (app->render == NULL) return;
    ajie_perf_render_begin(app->title);
    app->render(ctx, ctx->fb);
    ajie_perf_render_end();
}

void app_present(app_ctx_t* ctx, const app_desc_t* app, app_redraw_t redraw) {
    enum EpdDrawError result = EPD_DRAW_SUCCESS;
    ajie_perf_set_page(app->title);
    const int profile = ajie_prefs_refresh() % 3;
    // 阅读器有自己的刷新策略（present 回调）；落到这里时按柔和处理。/ The reader has its own policy; treat as Soft here.
    const bool smooth = (profile == PROFILE_SMOOTH || ajie_prefs_night()) && app != &app_book;
    // 夜间模式黑底残影更显眼，整屏清洁间隔减半。/ Ghosts show more on the black ground of night mode: half the cleaning budget.
    display_set_cleanup_budget(ajie_prefs_night() ? k_cleanup_milli[profile] / 2 : k_cleanup_milli[profile]);
    display_set_auto_promote(true);
    sync_text_mode();
    if (app->present != NULL && app->present(ctx, redraw)) return;
    switch (redraw) {
        case APP_REDRAW_NONE:
        case APP_REDRAW_DONE:
            return;
        case APP_REDRAW_AREA: {
            // 回调已经画好了 fb，这里只负责把它那一块推上屏：只有黑白变化 DU，有灰 GL16。
            // The callback already painted fb; push that rectangle: DU for black/white changes, GL16 with grays.
            EpdRect area = app->area_hint != NULL
                ? app->area_hint(ctx)
                : ui_content_refresh_area();
            result = update_display_area_auto(ctx->hl, area);
            break;
        }
        case APP_REDRAW_CLEAN:
            render_timed(ctx, app);
            ajie_achievement_popup_draw(ctx->fb);
            ajie_rel_notice_draw(ctx->fb);  // AJie 低电量等提示卡 / AJie notice card (low battery etc.)
            result = update_display_full(ctx->hl);
            break;
        case APP_REDRAW_FULL:
        case APP_REDRAW_PAGE:
        default:
            render_timed(ctx, app);
            ajie_achievement_popup_draw(ctx->fb);
            ajie_rel_notice_draw(ctx->fb);  // AJie 低电量等提示卡 / AJie notice card (low battery etc.)
            // 页面级：清晰档 FULL 用 GC16；残影到预算也 GC16；否则流畅自动波形、其余 GL16。
            // Page level: Crisp FULL is GC16; GC16 too once the ghost budget is reached; else Smooth auto, others GL16.
            if ((profile == PROFILE_CRISP && redraw == APP_REDRAW_FULL) || display_cleanup_due())
                result = update_display_full(ctx->hl);
            else if (ajie_prefs_smart_refresh() && app != &app_book)
                result = update_display_page_smart(ctx->hl, true);  // 按变化量选 DU/GL16 与区域 / pick DU/GL16 and region by the change
            else if (smooth) result = update_display_auto(ctx->hl);
            else result = update_display_mode(ctx->hl, APP_PAGE_REFRESH_MODE);
            break;
    }
    guard_draw_result(ctx->hl, result);
    s_last_present_ms = esp_timer_get_time() / 1000;  // 静置整理从这里起算 / idle settle counts from here
    s_settle_armed = true;
    // AJie OTA 健康判定：首页完成过正常整页刷新。/ AJie OTA health: the home page completed a normal full refresh.
    if (app == app_home_page()) ajie_rel_note_home(result == EPD_DRAW_SUCCESS);
}

// 中断边界先清页面装饰再清识别器。/ Clear decoration before resetting recognition.
static void cancel_gesture(app_ctx_t* ctx, const app_desc_t* app, ui_gesture_t* gesture) {
    if (gesture->active && app->on_gesture) {
        ui_gesture_event_t event = { .type = UI_GESTURE_CANCEL,
            .x0 = gesture->x0, .y0 = gesture->y0, .x = gesture->x, .y = gesture->y };
        const app_desc_t* requested = ctx->request_app;
        bool menu_requested = ctx->request_menu;
        bool return_requested = ctx->request_return;
        app_redraw_t redraw = app->on_gesture(ctx, &event);
        ctx->request_app = requested;
        ctx->request_menu = menu_requested;
        ctx->request_return = return_requested;
        ui_gesture_reset(gesture);
        app_present(ctx, app, redraw);
    }
    ui_gesture_reset(gesture);
}

static void present_page(app_ctx_t* ctx, const app_desc_t* app,
                         ui_gesture_t* gesture, app_redraw_t redraw) {
    if (redraw == APP_REDRAW_PAGE || redraw == APP_REDRAW_FULL || redraw == APP_REDRAW_CLEAN)
        cancel_gesture(ctx, app, gesture);
    app_present(ctx, app, redraw);
}

typedef struct {
    unsigned updates;
    int64_t last_ms;
    EpdRect area;
} menu_feedback_t;

// 菜单反馈只推叶内单行。/ Menu feedback pushes one local row only.
static void menu_feedback(app_ctx_t* ctx, const app_desc_t* current,
                          int leaf, int hit, bool pressed, menu_feedback_t* feedback) {
    EpdRect area;
    int row = hit - leaf * UI_MENU_ITEMS_PER_PAGE;
    if (!ui_menu_row_rect(leaf, row, &area)) return;
    ui_draw_menu_row_pressed(ctx->fb, current, leaf, row, pressed);
    if (feedback->updates == 0) feedback->area = area;
    else {
        int bottom = feedback->area.y + feedback->area.height;
        int next_bottom = area.y + area.height;
        if (area.y < feedback->area.y) feedback->area.y = area.y;
        feedback->area.height = (bottom > next_bottom ? bottom : next_bottom) - feedback->area.y;
    }
    feedback->updates++;
    feedback->last_ms = ctx->now_ms;
    guard_draw_result(ctx->hl, update_display_area_with(
        ctx->hl, &E0470_WAVEFORM, APP_DYNAMIC_REFRESH_MODE, area));
    if (feedback->updates >= UI_SETTLE_DU_MAX) {
        guard_draw_result(ctx->hl, update_display_area_with(
            ctx->hl, &E0470_WAVEFORM, MODE_GL16, feedback->area));
        feedback->updates = 0;
    }
}

// 切页：先让上一页收尾，再给新页一次 on_enter，最后整页画出来。
// Leave the old page, enter the new one, then present a full page.
static void switch_to(
    app_ctx_t* ctx, const app_desc_t** current, const app_desc_t* next
) {
    if (next == NULL || next == *current) return;
    if ((*current)->on_exit != NULL) (*current)->on_exit(ctx);
    if (*current == &app_book && display_ghost_milli() > 800) display_force_cleanup();  // 读完书回来：清掉正文残影
    *current = next;
    if (next->on_enter != NULL) next->on_enter(ctx);
    // 进阅读器总是整屏清一次（开书动画留下的黑块要清干净）。/ Entering the reader always cleans fully (the opening animation leaves black frames).
    app_present(ctx, next, next == &app_book ? APP_REDRAW_CLEAN : next->enter_full ? APP_REDRAW_FULL : APP_REDRAW_PAGE);
    ESP_LOGI(TAG, "page -> %s (internal free %u, largest %u)", next->title,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

// 菜单页不是 app，单独画。/ The menu is not an app; present it here.
static void present_menu(app_ctx_t* ctx, const app_desc_t* current, int leaf, menu_feedback_t* feedback) {
    feedback->updates = 0;
    sync_text_mode();
    if (display_take_white_exit()) {
        guard_draw_result(ctx->hl, update_display_white(ctx->hl));
    }
    ui_draw_menu_page(ctx->fb, current, leaf);
    guard_draw_result(ctx->hl, update_display_mode(ctx->hl, APP_PAGE_REFRESH_MODE));
}

// 空槽常带着抬起事件或残留坐标，不能进页面看到的快照；抬手后保留最后一次位置。
// Empty slots often carry lift events or stale coords; keep last position on lift.
static void debounce_touch(
    cst836u_touch_t* latest, const cst836u_touch_t* raw, bool released
) {
    if (raw->touched) {
        *latest = *raw;
        for (int i = 0; i < CST836U_MAX_POINTS; i++) {
            if (!latest->points[i].active) {
                memset(&latest->points[i], 0, sizeof(latest->points[i]));
            }
        }
    } else if (released) {
        latest->touched = false;
        latest->count = 0;
        for (int i = 0; i < CST836U_MAX_POINTS; i++) {
            latest->points[i].active = false;
        }
    }
    memcpy(latest->raw, raw->raw, sizeof(raw->raw));
}

// 阅读和系统两个槽都可能等着卡上字体。/ Both the reading and system slots may be waiting for a card font.
static bool try_load_saved_sd_font(bool allow_probe) {
    if (!ttf_font_saved_pending()) return false;

    read_pico_sd_info_t info;
    esp_err_t err = read_pico_sd_get_info(&info);
    if (err == ESP_ERR_NOT_FINISHED) return false;
    if (!info.mounted) {
        if (allow_probe && err == ESP_ERR_INVALID_STATE) read_pico_sd_start_probe();
        return false;
    }
    return ttf_font_reload_saved();
}

// 先停文件使用者，再换字体；此处只观察挂载，不卸载也不重新挂载。
// Stop file consumers before font fallback; observe mounting without unmounting or remounting.
static bool poll_media(app_ctx_t* ctx, const app_desc_t* current,
                       bool* mounted, bool* invalidated) {
    read_pico_sd_info_t info = {0};
    esp_err_t err = read_pico_sd_get_info(&info);
    if (err == ESP_ERR_NOT_FINISHED) return false;
    bool ready = err == ESP_OK && info.mounted;
    bool lost = *mounted && !ready;
    *mounted = ready;
    if (ready) *invalidated = false;
    if (!lost) return false;
    *invalidated = true;
    ajie_library_invalidate();  // AJie（A6）：拔卡/换卡后书库必须重扫 / AJie (A6): rescan the library after a card loss/swap
    if (current->on_media_lost) current->on_media_lost(ctx);
    if (ttf_font_any_sd()) ttf_font_unload();
    return true;
}

// 电源键和空闲超时共用：收掉手势，走锁屏路径，浅睡回来后重画。
// Shared by the power key and the idle timeout: cancel input, lock, redraw after light sleep.
static void lock_and_resume(
    app_ctx_t* ctx, const app_desc_t* current, ui_gesture_t* gesture,
    int* held_key, int* menu_pressed, menu_feedback_t* feedback,
    bool menu_open, int menu_leaf, bool* media_mounted, bool* media_invalidated,
    int64_t* last_media_poll_ms
) {
    *held_key = -1;
    s_pk_deadline = 0;  // 锁屏回来后第一下按键不能被当成“双击的第二下”/ the first press after unlocking must not count as the second of a double click
    cancel_gesture(ctx, current, gesture);
    if (*menu_pressed >= 0) {
        menu_feedback(ctx, current, menu_leaf, *menu_pressed, false, feedback);
    }
    *menu_pressed = UI_MENU_HIT_NONE;
    // 要断主机电时先让页面收尾（停网络、关传感器、存进度）；只有下电失败才会回到这里重新进页。
    // Before the host loses power let the page wind down (network, sensors, progress); re-enter only if power-down failed.
    const bool powers_down = app_lock_powers_down();
    if (powers_down && current->on_exit != NULL) current->on_exit(ctx);
    // AJie：提示卡不跟进锁屏；要下电时若这次开机已正常运行一阵就先确认 OTA（否则正常关机也会被回滚）。
    // AJie: the notice does not survive a lock; before powering down confirm the OTA if this boot has been healthy
    // (otherwise even a normal power-down would roll back).
    ajie_rel_notice_dismiss();
    if (powers_down) ajie_rel_before_power_down();
    enter_lock_and_sleep(ctx->hl, &s_lock_ignore_until_ms, ctx->acc);
    if (powers_down && current->on_enter != NULL) current->on_enter(ctx);
    ctx->now_ms = esp_timer_get_time() / 1000;
    poll_media(ctx, current, media_mounted, media_invalidated);
    *last_media_poll_ms = ctx->now_ms;
    ctx->consumed = true;
    ctx->pressed = false;
    ctx->released = false;
    // AJie（A7）：解锁时不再清屏，屏上是屏保就整页全像素 GC16 直接刷回当前页。
    // AJie (A7): unlock no longer clears; with the saver on the panel, push the page with one full-pixel GC16.
    const bool full = app_unlock_wants_full();
    // AJie 开机密码：先别露出原页，下一轮门卫切到密码页。/ AJie boot passcode: keep the page hidden; the guard switches next tick.
    if (ajie_guard_on_wake()) return;
    if (menu_open) present_menu(ctx, current, menu_leaf, feedback);
    else app_present(ctx, current, full ? APP_REDRAW_CLEAN : APP_REDRAW_PAGE);
}

// AJie 电量 ≤3%：当前页收尾（存进度、停网络）、落统计、画低电量屏，再让 PMU 关机；关不掉就回到原页继续。
// AJie battery ≤3%: let the page wind down (progress, network), flush stats, paint the low-battery screen, then
// let the PMU power off; if that fails, return to the page.
static void low_battery_off(app_ctx_t* ctx, const app_desc_t* current) {
    ajie_rel_notice_dismiss();
    if (current->on_exit != NULL) current->on_exit(ctx);
    ajie_stats_flush();
    ajie_rel_before_power_down();
    ajie_rel_draw_shutdown(ctx->fb);
    guard_draw_result(ctx->hl, update_display_full(ctx->hl));
    const esp_err_t err = app_enter_host_sleep(APP_SLEEP_OFF);
    ESP_LOGE(TAG, "low-battery power-off failed: %s", esp_err_to_name(err));
    if (current->on_enter != NULL) current->on_enter(ctx);
    app_present(ctx, current, APP_REDRAW_FULL);
}

void app_loop_run(const app_loop_config_t* config) {
    // AJie：设了开机密码时第一页是密码页。/ AJie: with a boot passcode the first page is the passcode page.
    const app_desc_t* current = ajie_guard_boot_page(config->first_app != NULL
        ? config->first_app
        : app_home_page());

    cst836u_info_t touch_info = { 0 };
    cst836u_get_info(config->tp, &touch_info);
    ajie_touch_catch_init(config->tp);
    ajie_debug_console_init();  // 串口调试命令口（握手后才生效，见 ajie_debug_console.h）/ serial debug command port (locked until a handshake)
    cst836u_touch_t latest = { 0 };

    app_ctx_t ctx = {
        .hl = config->hl,
        .fb = config->fb,
        .acc = config->acc,
        .tp = config->tp,
        .sensor_ready = config->sensor_ready,
        .continuous_ready = continuous_du_init(),
        .touch = &latest,
        .touch_info = &touch_info,
    };

    // AJie 夜间模式：连续 DU（水波纹、汉字描写）直接按物理极性推屏，夜间模式下关掉，页面退回普通刷新。
    // AJie night mode: continuous DU (ripple, hanzi pen) pushes in physical polarity, so it is off in night mode and pages fall back to normal refreshes.
    const bool cont_base = ctx.continuous_ready;
    bool was_touched = false;
    bool menu_open = false;
    ui_gesture_t gesture = {0};
    int menu_pressed = UI_MENU_HIT_NONE;
    menu_feedback_t feedback = {0};
    int menu_leaf = 0;
    // AJie：返回改成来源栈（最多 8 层），回首页时清空。/ AJie: a return stack (up to 8 levels), cleared on going home.
#define RETURN_DEPTH 8
    struct { const app_desc_t* app; int leaf, menu_leaf; bool to_menu; } ret[RETURN_DEPTH];
    int ret_n = 0;
    int held_key = -1;
    int64_t held_since_ms = 0;
    int64_t last_lock_poll_ms = 0;
    int64_t last_input_ms = esp_timer_get_time() / 1000;
    int64_t last_font_retry_ms = 0;
    int64_t last_media_poll_ms = 0;
    int64_t last_touch_ms = 0;       // A12：最近一次真实触摸 / last real touch
    int64_t last_tick_push_ms = 0;   // A12：上次 on_tick 触发的推屏 / last push caused by on_tick
    bool media_mounted = ttf_font_any_sd();
    bool media_invalidated = false;
    int edge = EDGE_NONE;
    uint16_t edge_y0 = 0;
    app_lock_ignore_for(APP_LOCK_IGNORE_BOOT_MS);
#if APP_LOOP_TOUCH_IRQ
    s_touch_irq_on = touch_irq_init(config->tp);
#endif

    if (current->on_enter != NULL) current->on_enter(&ctx);
    poll_media(&ctx, current, &media_mounted, &media_invalidated);
    // 首帧必须整屏 GC16：fb 里还是 app_main 画的开机图，DU 盖不掉。
    // First frame must be full GC16: fb still holds the splash; DU cannot cover it.
    app_present(&ctx, current, APP_REDRAW_FULL);
    ESP_LOGI(TAG, "UI ready on %s", current->title);
    // AJie（A3）：不再首帧就确认 OTA，改由 ajie_rel_tick 在“运行满 60 秒且有过输入（或首页又正常刷新过一次）”时确认。
    // AJie (A3): the OTA is no longer confirmed on the first frame; ajie_rel_tick confirms it after 60 s of uptime with
    // an input (or another normal home refresh).
    ajie_rel_ui_ready();

    while (true) {
        cst836u_touch_t touch = { 0 };
        esp_err_t err = ESP_OK;
        if (touch_read_due(config->tp, was_touched, esp_timer_get_time() / 1000)) err = cst836u_read(config->tp, &touch);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "CST836U read failed: %s", esp_err_to_name(err));
            memset(&touch, 0, sizeof(touch));
        }
        // 刷屏期间点按补发（实验）：先补“按下”，下一轮补“抬起”，手势识别照常认成一次点按。
        // Replay a tap made during a push (experiment): the down first, the up on the next round; the recognizer sees a normal tap.
        {
            static int s_replay_phase;
            static uint16_t s_replay_x, s_replay_y;
            if (s_replay_phase == 1) {
                // 抬起帧：touched=false，点位沿用。/ The up frame: touched=false, position kept.
                memset(&touch, 0, sizeof(touch));
                touch.x = s_replay_x; touch.y = s_replay_y;
                touch.points[0].x = s_replay_x; touch.points[0].y = s_replay_y; touch.points[0].event = 1;
                s_replay_phase = 0;
                err = ESP_OK;
            } else if (err == ESP_OK && !touch.touched && !was_touched && ajie_prefs_touch_catch() &&
                       ajie_touch_catch_take(&s_replay_x, &s_replay_y)) {
                memset(&touch, 0, sizeof(touch));
                touch.touched = true; touch.count = 1; touch.x = s_replay_x; touch.y = s_replay_y;
                touch.points[0].active = true; touch.points[0].event = 0; touch.points[0].x = s_replay_x; touch.points[0].y = s_replay_y;
                s_replay_phase = 1;
                ajie_touch_catch_note_replayed();
                ESP_LOGI(TAG, "replay tap caught during a push at (%u,%u)", (unsigned)s_replay_x, (unsigned)s_replay_y);
            }
        }

        // 调试控制台注入的合成触摸帧（冒烟测试用，没握手时队列永远是空的）。/ Synthetic touch frames from the debug console (smoke test; the queue stays empty without a handshake).
        {
            uint16_t dx, dy;
            bool dt;
            if (ajie_debug_touch_frame(&dx, &dy, &dt)) {
                memset(&touch, 0, sizeof(touch));
                touch.x = dx; touch.y = dy;
                touch.points[0].x = dx; touch.points[0].y = dy;
                if (dt) { touch.touched = true; touch.count = 1; touch.points[0].active = true; touch.points[0].event = 0; }
                else touch.points[0].event = 1;
                err = ESP_OK;
            }
        }
        const bool pressed = touch.touched && !was_touched;
        const bool released = !touch.touched && was_touched;
        debounce_touch(&latest, &touch, released);
        ctx.now_ms = esp_timer_get_time() / 1000;
        // 触摸、独占 PMU、以及声明不自动休眠的页都算活动。页面自己的轮询刷新不重置。
        // Touch, PMU-owning pages, and pages that block idle sleep count as activity. A page's own poll does not reset it.
        // 自动翻页时也不进空闲休眠。/ No idle sleep during auto page turning.
        // AJie 系统功能：屏幕常亮 / 夜间同步进行中也算活动。/ AJie system extras: keep-awake or a running night sync counts too.
        if (current->holds_pmu || current->blocks_idle_sleep || (current == &app_book && app_book_auto_turn_active())
            || ajie_sysx_keep_awake()
            || (err == ESP_OK && (touch.touched || released))) {
            last_input_ms = ctx.now_ms;
        }
        if (err == ESP_OK && (touch.touched || released)) last_touch_ms = ctx.now_ms;
        ctx.pressed = pressed;
        ctx.released = released;
        ctx.consumed = false;
        ctx.request_app = NULL;
        ctx.request_menu = false;
        ctx.request_return = false;
        ctx.request_full = false;
        ctx.request_lock = false;
        bool selected_from_menu = false;
        // AJie 门卫：密码 / 儿童休息 / 护眼要强制切页。/ AJie guard: passcode / kid rest / eye care force a page.
        ctx.request_app = ajie_guard_poll(&ctx, current);
        ajie_debug_loop_tick(current);
        if (!ctx.request_app) ctx.request_app = ajie_debug_take_request();
        if (ajie_debug_take_redraw()) app_present(&ctx, current, APP_REDRAW_CLEAN);

        if (ctx.now_ms - last_media_poll_ms >= MEDIA_POLL_INTERVAL_MS) {
            last_media_poll_ms = ctx.now_ms;
            if (poll_media(&ctx, current, &media_mounted, &media_invalidated)) {
                held_key = -1;
                cancel_gesture(&ctx, current, &gesture);
                menu_pressed = UI_MENU_HIT_NONE;
                ctx.consumed = true;
                ctx.pressed = ctx.released = false;
                was_touched = touch.touched;
                if (menu_open) present_menu(&ctx, current, menu_leaf, &feedback);
                else app_present(&ctx, current, APP_REDRAW_FULL);
                // 本轮旧输入不再触发动作，下一轮恢复正常事件处理。
                // Discard this tick's stale input, then resume normal dispatch next tick.
                vTaskDelay(pdMS_TO_TICKS(LOOP_TICK_MS));
                continue;
            }
        }

        if (err != ESP_OK) {
            held_key = -1;
            cancel_gesture(&ctx, current, &gesture);
            ctx.consumed = true;
            if (menu_pressed >= 0) menu_feedback(&ctx, current, menu_leaf, menu_pressed, false, &feedback);
            menu_pressed = UI_MENU_HIT_NONE;
        }
        // AJie：成就弹窗在时，第一下点按或按键只关掉弹窗。/ AJie: with an achievement popup up, the first tap or key only closes it.
        bool popup_swallow = false;
        if (pressed && err == ESP_OK && ajie_achievement_popup_showing()) {
            ajie_achievement_popup_dismiss();
            cancel_gesture(&ctx, current, &gesture);
            app_present(&ctx, current, APP_REDRAW_PAGE);
            ctx.consumed = true;
            popup_swallow = true;
        }
        if (pressed && err == ESP_OK) ajie_rel_note_input();
        // AJie 提示卡（低电量等）：第一下点按或按键只关掉它。/ AJie notice card: the first tap or key only closes it.
        if (pressed && err == ESP_OK && !popup_swallow && ajie_rel_notice_showing()) {
            ajie_rel_notice_dismiss();
            cancel_gesture(&ctx, current, &gesture);
            if (menu_open) present_menu(&ctx, current, menu_leaf, &feedback);
            else app_present(&ctx, current, APP_REDRAW_PAGE);
            ctx.consumed = true;
            popup_swallow = true;
        }
        if (pressed && err == ESP_OK && !popup_swallow) {
            held_key = -1;
            const int key = ui_key_hit_test(touch.x, touch.y);
            const bool handle_hit = ui_menu_handle_hit_test(touch.x, touch.y);
            edge = EDGE_NONE;
            if (!menu_open && key < 0 && !handle_hit && touch.count == 1) {
                if (touch.y < EDGE_TOP_BAND) edge = EDGE_TOP;
                else if (touch.y >= EDGE_BOTTOM_BAND_Y && touch.y < UI_KEY_AREA_TOP) edge = EDGE_BOTTOM;
                edge_y0 = touch.y;
            }
            ctx.consumed = true;
            if (key >= 0 || handle_hit) {
                cancel_gesture(&ctx, current, &gesture);
                if (menu_pressed >= 0) menu_feedback(&ctx, current, menu_leaf, menu_pressed, false, &feedback);
                menu_pressed = UI_MENU_HIT_NONE;
            }
            // AJie 三大金刚键：左 = 下拉面板（再按收起），中 = 首页，右 = 返回。阅读器在“阅读时按键翻页”打开时仍自己处理按键。
            // AJie navigation keys: left = pull-down panel (press again to close), middle = home, right = back.
            // The reader keeps its keys while "keys turn pages" is on.
            const bool reader_keys = (current == &app_book && (ajie_prefs_key_turn() || app_book_touch_locked())) ||
                                     (current == &app_ajie_score && app_ajie_score_wants_keys()) || current->game_keys;
            // AJie：学习/工具页先吃键；页面不处理（返回 NONE 且没发请求）就落到全局键位。
            // AJie: study/tool pages see the key first; if unhandled (NONE and no request) the global keys apply.
            bool nav_taken = false;
            if (key >= 0 && !menu_open && !reader_keys && current->nav_keys && current->on_key) {
                app_redraw_t nr = current->on_key(&ctx, key);
                if (nr != APP_REDRAW_NONE || ctx.request_app || ctx.request_return || ctx.request_menu) {
                    nav_taken = true;
                    present_page(&ctx, current, &gesture, nr);
                    if (key == UI_KEY_2 && touch.count == 1) {
                        held_key = key;
                        held_since_ms = ctx.now_ms;
                    }
                }
            }
            if (nav_taken) {
            } else if (key >= 0 && !menu_open && !reader_keys) {
                if (key == UI_KEY_1) {
                    if (current == app_panel_page()) ctx.request_return = true;
                    else ctx.request_app = app_panel_page();
                } else if (key == UI_KEY_2) {
                    if (current != app_home_page()) ctx.request_app = app_home_page();
                    else app_present(&ctx, current, APP_REDRAW_CLEAN);  // 在首页按中键：清一次残影 / On home: clear ghosting
                } else if (key == UI_KEY_3) {
                    if (current != app_home_page()) ctx.request_return = true;
                }
            } else if (key >= 0 && current->owns_keys && !menu_open) {
                app_redraw_t redraw = current->on_key ? current->on_key(&ctx, key) : APP_REDRAW_NONE;
                present_page(&ctx, current, &gesture, redraw);
                if ((current->on_key_long || ((current->game_keys || current->nav_keys) && key == UI_KEY_2)) && touch.count == 1) {
                    held_key = key;
                    held_since_ms = ctx.now_ms;
                }
            } else if (key == UI_KEY_2) {
                if (menu_open) {
                    feedback.updates = 0;
                    ui_draw_menu_page(ctx.fb, current, menu_leaf);
                    guard_draw_result(ctx.hl, update_display_full(ctx.hl));
                } else if (current->present != NULL && current->present(&ctx, APP_REDRAW_FULL)) {
                } else if (current->render != NULL) {
                    current->render(&ctx, ctx.fb);
                    guard_draw_result(ctx.hl, update_display_full(ctx.hl));
                }
            } else if (key == UI_KEY_3 || handle_hit) {
                // AJie：没有演示菜单，KEY3 和底栏把手都回首页。/ AJie: no demo menu; KEY3 and the bar handle go home.
                if (current != app_home_page()) ctx.request_app = app_home_page();
            } else if (key >= 0 && menu_open) {
                int next = menu_leaf + (key == UI_KEY_1 ? -1 : 1);
                if (next >= 0 && next < ui_menu_leaf_count()) {
                    menu_leaf = next;
                    present_menu(&ctx, current, menu_leaf, &feedback);
                }
            } else if (key >= 0) {
                app_redraw_t redraw = current->on_key ? current->on_key(&ctx, key) : APP_REDRAW_NONE;
                if (redraw == APP_REDRAW_NONE)
                    ESP_LOGI(TAG, "KEY%d pressed, no action bound", key + 1);
                present_page(&ctx, current, &gesture, redraw);
            } else if (menu_open) {
                int hit = ui_menu_hit_test(touch.x, touch.y, menu_leaf);
                if (hit == UI_MENU_HIT_PREV || hit == UI_MENU_HIT_NEXT) {
                    menu_leaf += hit == UI_MENU_HIT_NEXT ? 1 : -1;
                    present_menu(&ctx, current, menu_leaf, &feedback);
                } else if (hit >= 0 && touch.count == 1) {
                    menu_pressed = hit;
                    menu_feedback(&ctx, current, menu_leaf, hit, true, &feedback);
                }
            } else if (current->on_gesture) {
                ctx.consumed = false;
            } else {
                // 旧页按下先收到 consumed=true，仅 NONE 为同轮 tick 放行。
                // Legacy press sees consumed=true; only NONE clears it for this tick.
                app_redraw_t redraw = current->on_touch
                    ? current->on_touch(&ctx, &latest) : APP_REDRAW_NONE;
                app_present(&ctx, current, redraw);
                if (redraw == APP_REDRAW_NONE) ctx.consumed = false;
            }
        }
        if (err == ESP_OK) was_touched = touch.touched;
        if (menu_open && menu_pressed >= 0) {
            int hit = ui_menu_hit_test(latest.x, latest.y, menu_leaf);
            if (touch.count > 1 || hit != menu_pressed || released) {
                int chosen = menu_pressed;
                menu_feedback(&ctx, current, menu_leaf, chosen, false, &feedback);
                menu_pressed = UI_MENU_HIT_NONE;
                if (released && err == ESP_OK && hit == chosen) {
                    menu_open = false;
                    ctx.request_app = app_at(chosen);
                    selected_from_menu = true;
                    if (ctx.request_app == current) app_present(&ctx, current, APP_REDRAW_PAGE);
                }
            }
        }
        // 抬手时判定边缘手势；命中就取消页面这次手势，改为切页。轻点仍照常交给页面。
        // Decide edge gestures on release; on a hit cancel the page gesture and switch. Taps still reach the page.
        if (edge != EDGE_NONE && (touch.count > 1 || menu_open || err != ESP_OK)) edge = EDGE_NONE;
        if (edge != EDGE_NONE && released) {
            const int dy = (int)latest.y - (int)edge_y0;
            const app_desc_t* target = NULL;
            if (edge == EDGE_TOP && dy >= EDGE_MIN_TRAVEL) target = app_panel_page();
            else if (edge == EDGE_BOTTOM && dy <= -EDGE_MIN_TRAVEL) target = app_home_page();
            edge = EDGE_NONE;
            if (target != NULL) {
                cancel_gesture(&ctx, current, &gesture);
                ctx.consumed = true;
                if (target != current) ctx.request_app = target;
            }
        }
        // 有新解锁的成就就在非阅读页弹出来。/ Pop newly unlocked achievements outside the reader.
        if (!menu_open && current != &app_book && !ajie_achievement_popup_showing() && !touch.touched &&
            ajie_achievement_popup_take()) {
            app_present(&ctx, current, APP_REDRAW_PAGE);
        }
        if (!menu_open && current->on_gesture && err == ESP_OK && !ctx.request_app && !popup_swallow) {
            ui_gesture_event_t event;
            if (ui_gesture_feed(&gesture, &ctx, &event)) {
                app_redraw_t redraw = current->on_gesture(&ctx, &event);
                present_page(&ctx, current, &gesture, redraw);
                if (redraw != APP_REDRAW_NONE) ctx.consumed = true;
            }
        }

        ctx.continuous_ready = cont_base && !display_invert();
        ctx.now_ms = esp_timer_get_time() / 1000;
        rails_idle_check(ctx.now_ms);
        // AJie 可靠性：OTA 健康确认、崩溃计数清零、coredump 转存、NVS 余量、低电量。
        // AJie reliability: OTA confirmation, crash-counter reset, coredump export, NVS headroom, low battery.
        ajie_rel_set_reading(current == &app_book);  // 剩余时间估算：读书/待机分开 / time-left estimate: reading vs standby
        switch (ajie_rel_tick(ctx.now_ms, !current->holds_pmu)) {
            case AJ_REL_NOTICE:
                if (!menu_open && !touch.touched) {
                    const EpdRect r = ajie_rel_notice_draw(ctx.fb);
                    guard_draw_result(ctx.hl, update_display_area_with(ctx.hl, &E0470_WAVEFORM, MODE_GL16, r));
                }
                break;
            case AJ_REL_SHUTDOWN: low_battery_off(&ctx, current); break;
            default: break;
        }
        ajie_time_poll();
#if APP_LOOP_HEAP_PROBE
        {
            static bool s_heap_probe_done;
            if (!s_heap_probe_done && ctx.now_ms > 25000) {
                s_heap_probe_done = true;
                ESP_LOGI(TAG, "heap probe: internal free=%u largest=%u min=%u psram free=%u",
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
                static const char* const names[] = {"main", "IDLE0", "IDLE1", "ipc0", "ipc1", "esp_timer", "tiT", "sys_evt",
                                                    "wifi", "httpd", "book_prep", "usbd", "tcatch", "bz_job", "sdcard"};
                for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
                    TaskHandle_t th = xTaskGetHandle(names[i]);
                    if (th) ESP_LOGI(TAG, "heap probe: task %-10s stack high-water %u bytes free", names[i],
                                     (unsigned)uxTaskGetStackHighWaterMark(th));
                }
                heap_caps_dump(MALLOC_CAP_INTERNAL);
            }
        }
#endif
        // AJie 提醒与定时关机：到点切到提醒卡；自检、传书时不打断，离开后再弹。/ AJie reminders and scheduled off: switch to
        // the alert card when due; self-test and transfer are not interrupted, the card shows after leaving them.
        if (ajie_alarm_poll() != AJ_ALERT_NONE && current != &app_ajie_alert && !current->holds_pmu && !ctx.request_app &&
            current != &app_transfer && current != &app_ajie_transfer)
            ctx.request_app = &app_ajie_alert;

        // 电源键短按或空闲超时 = 锁屏。自检页要连着占用 PMU，这时不抢它的事件队列。
        // Short power-key press or idle timeout locks. A page that holds the PMU keeps its event queue.
        // AJie：阅读时电源键翻页（单击下一页、双击上一页）。有页数待定时轮询加密到 100 ms。
        // AJie: power-key page turns while reading (click = next, double click = previous); poll at 100 ms while one is pending.
#if APP_LOOP_PMU_INT_PROBE
        {
            static int s_probe_lvl = -1;
            const int lvl = gpio_get_level((gpio_num_t)READ_PICO_IOE_INT_GPIO);
            if (lvl != s_probe_lvl) {
                ESP_LOGI(TAG, "probe: ioe_int %d -> %d at %lld ms", s_probe_lvl, lvl, (long long)ctx.now_ms);
                s_probe_lvl = lvl;
            }
        }
#endif
        const bool pk_on = !menu_open && current->wants_power_clicks && current->on_power_click && current->wants_power_clicks();
        if (!pk_on) s_pk_count = 0;
        if (read_pico_pmu_ready() && !current->holds_pmu
            && PMU_POLL_DUE(ctx.now_ms - last_lock_poll_ms, ajie_rel_lean() ? (pk_on ? 60 : 500) : (pk_on ? 25 : APP_LOCK_POLL_MS))) {
            last_lock_poll_ms = ctx.now_ms;
            PMU_GATE_CLEAR();
            read_pico_pmu_set_click_on_down(pk_on);
            const int clicks = read_pico_pmu_take_key_clicks();
            // 先翻再说：单击立即下一页，不等双击窗口；上一页翘起的第二击（上一次翻页结束后 PK_DOUBLE_MS 内）= 退回两页，净效果是上一页。
            // Turn first: a click goes to the next page at once, no double-click wait; a second click within PK_DOUBLE_MS after that
            // turn finishes steps back two pages (net previous). Two clicks in one poll = previous directly.
            if (pk_on && clicks > 0 && ctx.now_ms >= s_lock_ignore_until_ms) {
                // 双击判断用 PMU 自己的按下时间戳，不受刷屏耗时影响：两次按下间隔 <= PK_GAP_MS 才算双击。
                // Double click is judged on the PMU's own key-down timestamps, so refresh time does not matter: gap <= PK_GAP_MS.
                const bool dbl = ajie_prefs_pwr_dbl() && read_pico_pmu_click_gap_ms() <= PK_GAP_MS;
                int dir;
                if (clicks >= 2) dir = dbl ? -1 : (clicks > 4 ? 4 : clicks);  // 刷新期间攒下的多次按键合并成一次翻 n 页 / presses piled up during a refresh merge into one n-page turn
                else if (dbl && s_pk_deadline > 0 && ctx.now_ms <= s_pk_deadline) dir = -2;
                else dir = 1;
                present_page(&ctx, current, &gesture, current->on_power_click(&ctx, (current != &app_book && dir == -2) ? -1 : (current != &app_book && dir >= 2) ? 1 : dir));
                s_pk_deadline = (dir == 1) ? esp_timer_get_time() / 1000 + PK_DOUBLE_MS : 0;
                last_input_ms = esp_timer_get_time() / 1000;
            } else if (!pk_on && clicks > 0) {
                if (ctx.now_ms < s_lock_ignore_until_ms) {
                    ESP_LOGI(TAG, "ignore boot KEY_SHORT");
                } else {
                    lock_and_resume(
                        &ctx, current, &gesture, &held_key, &menu_pressed, &feedback,
                        menu_open, menu_leaf, &media_mounted, &media_invalidated,
                        &last_media_poll_ms
                    );
                    last_input_ms = ctx.now_ms;
                }
            } else if (read_pico_pmu_take_key_long()) {
                // AJie 长按电源键：电源菜单（关机 / 重启 / 休眠 / 截屏）。/ AJie long power press: the power menu.
                if (current != &app_ajie_power && ctx.now_ms >= s_lock_ignore_until_ms) ctx.request_app = &app_ajie_power;
                last_input_ms = ctx.now_ms;
            } else if (ctx.now_ms >= s_lock_ignore_until_ms && ajie_rel_auto_sleep_min() > 0
                       && ctx.now_ms - last_input_ms >= (int64_t)ajie_rel_auto_sleep_min() * 60000) {
                ESP_LOGI(TAG, "idle lock");
                lock_and_resume(
                    &ctx, current, &gesture, &held_key, &menu_pressed, &feedback,
                    menu_open, menu_leaf, &media_mounted, &media_invalidated,
                    &last_media_poll_ms
                );
                last_input_ms = ctx.now_ms;
            }
        }

        // AJie 静置整理（设置里开了才做）：页面静止 45 s、没人碰、不在阅读器和夜间、残影账有一定量时，做一次不闪的整屏 GL16。
        // AJie idle settle (only when enabled): after 45 s of stillness, no touch, not in the reader or night mode, and a
        // ghost ledger worth cleaning, one flash-free whole-screen GL16 pulls back the gray drift.
        if (s_settle_armed && ajie_prefs_idle_settle() && !ajie_prefs_night() && !menu_open && !touch.touched &&
            current != &app_book && !current->holds_pmu && !ctx.request_app && !ctx.request_menu && !ctx.request_return &&
            ctx.now_ms - last_input_ms >= IDLE_SETTLE_MS && ctx.now_ms - s_last_present_ms >= IDLE_SETTLE_MS &&
            display_ghost_milli() >= IDLE_SETTLE_GHOST_MILLI) {
            s_settle_armed = false;
            guard_draw_result(ctx.hl, display_settle(ctx.hl));
            s_last_present_ms = esp_timer_get_time() / 1000;
        }

        // 设置里存的字体在 SD 卡上，开机时卡可能还没挂好，这里定期重试。
        // The saved font lives on the card; retry until the mount is ready.
        // The saved font lives on the card; retry until the mount is ready.
        if (ctx.now_ms - last_font_retry_ms >= FONT_RETRY_INTERVAL_MS) {
            last_font_retry_ms = ctx.now_ms;
            if (try_load_saved_sd_font(!media_invalidated)) {
                held_key = -1;
                cancel_gesture(&ctx, current, &gesture);
                ctx.consumed = true;
                menu_pressed = UI_MENU_HIT_NONE;
                if (menu_open) {
                    present_menu(&ctx, current, menu_leaf, &feedback);
                } else {
                    app_present(&ctx, current, APP_REDRAW_FULL);
                }
                ESP_LOGI(TAG, "TTF font ready");
            }
        }

        if (held_key >= 0) {
            if (menu_open || ctx.request_app || ctx.request_menu || ctx.request_return || !touch.touched ||
                touch.count != 1 || ui_key_hit_test(touch.x, touch.y) != held_key ||
                ctx.now_ms < held_since_ms) {
                held_key = -1;
            } else if (!pressed && ctx.now_ms - held_since_ms >= UI_LONG_PRESS_MS) {
                int key = held_key;
                held_key = -1;
                ctx.consumed = true;
                if ((current->game_keys || current->nav_keys) && key == UI_KEY_2) ctx.request_app = app_home_page();  // 游戏里长按中键回首页
                else present_page(&ctx, current, &gesture, current->on_key_long(&ctx, key));
            }
        }
        if (!menu_open && !ctx.request_app && !ctx.request_menu && !ctx.request_return && current->on_tick != NULL) {
            app_redraw_t redraw = current->on_tick(&ctx);
            if (redraw == APP_REDRAW_PAGE || redraw == APP_REDRAW_FULL) held_key = -1;
            present_page(&ctx, current, &gesture, redraw);
            // AJie（A12）：稀疏的定时刷新（如每分钟的时钟）且最近没人碰屏，刷完很快断 HV 轨；秒级动画不受影响。
            // AJie (A12): for sparse timed refreshes (e.g. the minute clock) with no recent touch, drop the HV
            // rails soon after; per-second animations keep the normal keepalive.
            if (redraw != APP_REDRAW_NONE) {
                if (!touch.touched && ctx.now_ms - last_touch_ms >= RAILS_QUIET_TOUCH_MS &&
                    ctx.now_ms - last_tick_push_ms >= RAILS_SPARSE_TICK_MS)
                    display_rails_idle_soon();
                last_tick_push_ms = ctx.now_ms;
            }
        }
        if (menu_open && feedback.updates > 0
            && ctx.now_ms - feedback.last_ms >= UI_SETTLE_IDLE_MS) {
            guard_draw_result(ctx.hl, update_display_area_with(
                ctx.hl, &E0470_WAVEFORM, MODE_GL16, feedback.area));
            feedback.updates = 0;
        }
        if (!menu_open) feedback.updates = 0;
        // 返回来源优先；普通请求仍按切页优先处理。
        // Return requests win; ordinary requests still prioritize page switches.
        // AJie：页面要菜单就回首页。/ AJie: a page asking for the menu goes home instead.
        if (ctx.request_menu && !ctx.request_app && !ctx.request_return) {
            ctx.request_menu = false;
            if (current != app_home_page()) ctx.request_app = app_home_page();
        }
        // AJie 门卫：解锁前、休息时、儿童模式下拦下不该去的页。/ AJie guard: drop requests while locked, resting or in kid mode.
        if ((ctx.request_app || ctx.request_return) && !ajie_guard_allow(current, ctx.request_app, ctx.request_return)) {
            ctx.request_app = NULL;
            ctx.request_return = false;
        }
        const bool want_lock = ctx.request_lock;
        if (ctx.request_return || ctx.request_app || ctx.request_menu) {
            held_key = -1;
            const app_desc_t* next = ctx.request_app;
            const bool go_back = ctx.request_return;
            const bool go_full = ctx.request_full;
            cancel_gesture(&ctx, current, &gesture);
            menu_pressed = UI_MENU_HIT_NONE;
            ctx.request_app = NULL;
            ctx.request_menu = false;
            ctx.request_return = false;
            ctx.consumed = true;
            if (go_back && ret_n == 0 && current != app_home_page()) {
                // 没有来源页就回首页。/ No origin page: go home.
                menu_open = false;
                switch_to(&ctx, &current, app_home_page());
            } else if (go_back) {
                menu_open = false;
                if (ret_n > 0) {
                    ret_n--;
                    menu_open = ret[ret_n].to_menu;
                    menu_leaf = ret[ret_n].menu_leaf;
                    if (current->on_exit) current->on_exit(&ctx);
                    current = ret[ret_n].app;
                    if (current->on_enter) current->on_enter(&ctx);
                    // 初始化后恢复通用页码，避免 on_enter 的默认页码覆盖来源。
                    // Restore the shared leaf after initialization overrides its default.
                    ctx.leaf = ret[ret_n].leaf;
                }
                if (menu_open) present_menu(&ctx, current, menu_leaf, &feedback);
                else app_present(&ctx, current, go_full ? APP_REDRAW_CLEAN : APP_REDRAW_PAGE);
            } else if (next) {
                if (next == app_home_page()) ret_n = 0;  // 回首页清空来源栈 / Going home clears the stack
                // 从面板出发时，来源仍记面板之前的那一页。/ Leaving the panel keeps the page before it as the origin.
                else if (next != current && current != app_panel_page()) {
                    if (ret_n == RETURN_DEPTH) {
                        memmove(&ret[0], &ret[1], sizeof(ret[0]) * (RETURN_DEPTH - 1));
                        ret_n--;
                    }
                    ret[ret_n].app = current;
                    ret[ret_n].leaf = ctx.leaf;
                    ret[ret_n].to_menu = selected_from_menu;
                    ret[ret_n].menu_leaf = menu_leaf;
                    ret_n++;
                }
                menu_open = false;
                switch_to(&ctx, &current, next);

            } else {
                menu_open = true;
                menu_leaf = ui_menu_leaf_for_app(current);
                present_menu(&ctx, current, menu_leaf, &feedback);
            }
        }
        if (want_lock) {
            // 面板“锁屏”：和电源键同一条路径。/ Panel "lock": the same path as the power key.
            lock_and_resume(
                &ctx, current, &gesture, &held_key, &menu_pressed, &feedback,
                menu_open, menu_leaf, &media_mounted, &media_invalidated,
                &last_media_poll_ms
            );
            last_input_ms = ctx.now_ms;
        }
        // AJie 系统功能：截屏、通知来源、夜间同步。/ AJie system extras: screenshots, notification sources, night sync.
        ajie_sysx_tick(&ctx, current, menu_open);
        loop_wait(&ctx, current, was_touched || held_key >= 0 || edge != EDGE_NONE ||
                                 (menu_open && feedback.updates > 0));
    }
}
