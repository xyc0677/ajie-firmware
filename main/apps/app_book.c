/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 图书书架、阅读、目录与页内进度；文件解析和排版由book模块负责。
 * Book shelf, reader, TOC and progress; book modules own parsing and pagination.
 *
 * 冻结：Phase4b统一手势入口并接管三键为上页/工具条/下页；工具条保留强刷，长按中键或把手打开演示菜单。屏幕翻页在抬起提交，不画按下态。
 * 晃动实验默认关，只翻下一页；离页关闭AOI2并休眠。render只绘图。
 * 预渲染回调返回前收齐，避免菜单/锁屏绕过页内TTF锁。
 * 普通翻页正文与页脚分区刷新；页脚只驱动变化像素，整屏强刷仍清全屏。
 * 中键按下切工具条，持续按住500ms返回演示菜单（用户新增快捷出口）。
 * 用户授权基础管理：长按书架先看完整详情，清进度与删文件分别确认；失败保留待重试记录，不自动回收其他书进度。
 * 用户修订：单本管理为书架弹窗；管理页用于批量操作。分页和排序保留勾选，筛选/应用搜索及重扫清除勾选。
 * 失败进度仅按变更路径失效；删除后的清理重试保留到本次开机结束，不随切页释放。
 * 卡失效时先保存进度并关闭阅读资源，再由主循环回退字体；禁止自动续读失效挂载。
 * 用户修订：进入书架只询问续读，确认前不打开上次图书，避免大书阻塞书架。
 * 用户修订：图片点击后才加载，预览返回不改变正文分页；只缓存当前章节最近查看的一幅图，已读重复位置不冒充全书首次位置。
 * AJie 修订（设计要求，移植 CrossMux 思路）：阅读中中键长按改为加/删书签（AJie 没有演示菜单，回首页走底栏把手和工具栏）；
 * 点按分区改为左 1/3 上页、右 1/3 下页、中间工具栏；工具栏/目录/书签/设置面板/读完卡片用 AJie 卡片画，不画按下态。
 * AJie revision (user request, CrossMux ideas): holding the middle key while reading toggles a bookmark (AJie has no demo
 * menu; the bar handle and toolbar still leave); taps split into left third previous, right third next, middle toolbar;
 * toolbar, contents, bookmarks, settings sheet and end-of-book card use AJie cards without pressed states.
 * Frozen: Phase4b uses the shared gesture entry and owns previous/tools/next keys; the toolbar keeps full refresh and the middle-key hold or handle opens the demo menu. Screen turns commit on release without pressed decoration.
 * Shake is experimental, off by default, forward only; exit disables AOI2 and sleeps it. Render only paints.
 * Join preparation before returning callbacks so menus/lock cannot race the page-local TTF lock.
 * Ordinary turns refresh body and footer separately; the footer drives changed pixels only, while full refresh still clears the whole screen.
 * Middle-key press toggles tools; holding for 500ms opens the demo menu, as requested.
 * User-authorized management shows full details before separate clear/delete confirmations; retain failed saves for retry without pruning other books.
 * User revision: single-book actions use a shelf dialog; full management is for batches. Paging/sorting preserve selection; filtering/applied search and rescanning clear it.
 * Invalidate failed progress only for changed paths; retain deletion cleanup retries across page exits for this boot.
 * Lost media saves progress and closes reader resources before global font fallback; never auto-resume an invalid mount.
 * User revision: offer resume on shelf entry; open the previous book only after confirmation to keep the shelf available.
 * User revision: load images only after a tap and return without repagination; cache one viewed image in the current chapter and distinguish visited-chapter origins from the first occurrence in the whole book.
 * AJie 修订（设计要求）：插图在正文里按比例直接显示（主任务解码到 PSRAM，最多缓存几幅，预渲染线程不解码），点图仍可全屏预览；
 * 页眉/页脚各项可关，全关即沉浸（正文向下多排、把手隐藏）；排版可调行距/边距/缩进/段距，改后保持位置重排；
 * 翻页可选滑动动画（跟随 DU 逐条竖带 + GL16 收尾）；解析遇内存不足先释放缓存重试，并打 "reader heap" 日志。
 * AJie revision (user request): illustrations render inline at proportional size (decoded to PSRAM on the main task, a few
 * cached, never decoded by the preparation task) and a tap still previews them full screen; header/footer items can be
 * turned off, all off being immersive (the body grows and the handle hides); line pitch/margins/indent/paragraph gap are
 * adjustable and repaginate in place; an optional slide animation turns pages (follow-DU bands plus a GL16 finish);
 * out-of-memory parsing frees caches and retries once, with "reader heap" logs.
 * AJie 修订（用户真机反馈）：翻页动画改为“跟手”（默认开）：拖动时新页逐条 DU 揭开、交界画书页边，抬手补完或取消，
 * 收尾按屏上实际状态改写 back_fb 再整页 GL16/GC16，柔和模式推迟到停手后；阅读时一律隐藏回首页把手；
 * 直开在进页时就开书；插图尺寸排到才探测、按版心解码；各阶段打 "reader time" 耗时日志。
 * AJie revision (device feedback): the page animation is now "follow" (on by default): dragging uncovers the new page
 * strip by strip with DU and a page-edge line, release completes or cancels, and the finish rewrites back_fb to the
 * panel's real state before one GL16/GC16 page refresh, deferred until the finger rests in soft mode; the home handle
 * is always hidden while reading; direct opens load the book on entry; image sizes are probed when reached and images
 * decode to the body size; each stage logs "reader time".
 * AJie 修订（用户真机反馈“要 Kindle 那种感觉”“下方留白太多”）：默认翻页改为 Kindle 式（无动画，二值 DU 约 60 ms
 * 出新页，停手 400 ms 后整屏 GL16 补灰阶，每 N 页 GC16 闪一次，N 可设），跟手改为可选；页脚贴底、正文紧接其上，
 * 行数取整的余量均摊到行间；目录/书签列表铺到底栏上方，阅读设置每页的行铺满卡片。
 * AJie revision (device feedback "make it feel like a Kindle", "too much space at the bottom"): page turns default to
 * Kindle style (no animation: a binary DU shows the new page in ~60 ms, a whole-screen GL16 restores grays 400 ms after
 * input rests, a GC16 flash every N pages, N configurable), with follow as an option; the footer hugs the bottom with
 * the body right above it and whole-line leftovers spread across rows; contents/bookmark lists run down to the bottom
 * bar and each settings tab's rows fill the card.
 * AJie 修订（阅读三期，用户真机反馈“换一页模糊一下闪一下”“翻页太生硬”“还有残影”）：阅读专用刷新方式（清晰文字/灰阶平滑/
 * 每页全刷/极速，按用户存，工具栏一点即切），每页只变一次、不再“DU 出页 + 停手补 GL16”；正文帧在预渲染线程二值化；
 * 仿真翻页（书页卷曲，点按自动播放、拖动跟手），跟随 DU 逐帧只推变化列，落定一步按方式驱动到底；换章可整屏刷新；
 * 工具栏/面板开合只推变化像素；EPUB 书目索引缓存到 TF 卡（/sdcard/.ajie/bookidx）。
 * AJie revision (reading phase 3, device feedback "each turn blurs then flashes", "turning feels stiff", "still
 * ghosting"): reader refresh modes (crisp text / smooth gray / flash every page / fast, per user, one tap on the
 * toolbar), each page changes once - no more "DU, then GL16 when input rests"; body frames are binarized on the
 * preparation task; a page curl (taps auto-play it, drags follow the finger) pushes only changed columns with follow DU
 * and lands in one step that drives every pixel home; optional chapter flash; toolbar/sheet open and close push changed
 * pixels only; EPUB book indexes are cached on the card (/sdcard/.ajie/bookidx).
 * AJie 修订（阅读二期）：修预排版竞态（A5）——绘制锁改递归互斥量，free_book 在锁内释放正文/排版/插图，离页时
 * 通知预渲染线程退出并等它自己删除（不再 vTaskDelete 一个可能持锁的任务）；竖排、横屏或倒置时呈现前先收齐预渲染
 * （它会临时切 epdiy 旋转）。新增：漫画/图片书（CBZ、图片目录、纯图片 PDF）、竖排、简繁转换、生词释义、阅读计划、
 * 防误触锁（长按中键解锁）、屏幕方向（手动或重力自动，横屏重排版心、触摸坐标换算）。
 * AJie revision (reading phase 2): fixes the preparation race (A5) - the draw lock is a recursive mutex, free_book
 * releases text/layout/images under it, and leaving the page asks the preparation task to exit and waits for it to
 * delete itself (never vTaskDelete a task that may hold the lock); with vertical text, landscape or inverted
 * orientation the preparation is joined before presenting (it briefly switches the epdiy rotation). New: comics and
 * picture books (CBZ, image folders, image-only PDF), vertical text, Simplified/Traditional conversion, glosses,
 * reading plans, a touch lock (hold the middle key to unlock) and screen orientation (manual or gravity, landscape
 * repaginates the body and maps touch coordinates).
 */
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "ajie_i18n.h"
#include "ajie_book_search.h"
#include "ajie_bookmarks.h"
#include "ajie_common.h"
#include "ajie_gloss.h"
#include "ajie_reader_comic.h"
#include "app_book_internal.h"
#include "continuous_du.h"
#include "ajie_reader_curl.h"
#include "ajie_reader_more.h"
#include "ajie_zhconv.h"
#include "book_comic.h"
#include "book_lex.h"
#include "ajie_library.h"
#include "ajie_highlights.h"
#include "ajie_prefs.h"
#include "ajie_kosync.h"
#include "ajie_sync_cfg.h"
#include "ajie_reader_extras.h"
#include "ajie_reader_marks.h"
#include "ajie_stats.h"
#include "ajie_ui.h"
#include "app.h"
#include "book_epub.h"
#include "app_registry.h"
#include "book_layout.h"
#include "book_policy.h"
#include "book_progress.h"
#include "book_source.h"
#include "book_store.h"
#include "display.h"
#include "e0470_epaper_waveform.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "read_pico_init.h"
#include "read_pico_sd.h"
#include "read_pico_search.h"
#include "settings.h"
#include "ttf_font.h"
#include "ui_kit.h"
#include "ui_gesture.h"
#include "ui_menu.h"

#define BOOK_ROWS 7
#define BOOK_TOC_ROWS AJ_RX_LIST_ROWS
#define BOOK_PX_MIN 36
#define BOOK_PX_MAX 72
#define BOOK_PX_STEP 4
#define BOOK_SHAKE_THS_MG 192
#define BOOK_SHAKE_DUR 2
#define BOOK_SIZE_SETTLE_MS 400
#define BOOK_ANIM_BANDS 6            // 翻页动画竖带数 / Page-turn animation bands

// AJie：NOTES 书摘列表，FIND 全书搜索结果，INPUT 屏幕键盘（搜索词/批注）。
// AJie: NOTES the highlights list, FIND full-book search results, INPUT the on-screen keyboard (query or note).
typedef enum { SHELF, READING, TOC, MANAGE, BULK, SEARCH, BOOKMARKS, NOTES, FIND, INPUT } book_view_t;
// 目录、书签和书摘共用一套列表画法与几何。/ Contents, bookmarks and notes share one list layout.
#define IS_LIST(v) ((v) == TOC || (v) == BOOKMARKS || (v) == NOTES)
#define BOOK_TOAST_MS 2000
typedef struct {
    char name[256];
    char path[BOOK_STORE_PATH_MAX];
    uint32_t size;
    bool is_flash;
    bool has_progress;
    uint8_t pct;
    uint32_t recent;
    bool selected, removed, search_match;
} shelf_entry_t;

static const char* TAG = "book";
static book_view_t s_view;
static shelf_entry_t* s_shelf;
static size_t s_shelf_capacity;
static int s_count, s_visible_count, s_filter;
static bool s_recent_sort;
static shelf_entry_t s_managed;
static bool s_delete_confirm, s_file_removed;
static char s_shelf_warning[128], s_manage_message[128];
static char s_query[65], s_search_draft[65], s_batch_message[128];
static book_view_t s_search_parent;
static bool s_batch_confirm, s_batch_delete;
typedef struct pending_progress {
    char path[BOOK_STORE_PATH_MAX];
    book_progress_t value;
    bool dirty, progress_saved;
    book_progress_watch_t* watch;
    struct pending_progress* next;
} pending_progress_t;
static pending_progress_t* s_pending;
typedef struct delete_retry {
    shelf_entry_t entry;
    struct delete_retry* next;
} delete_retry_t;
static delete_retry_t* s_delete_retries;
static char s_latest_path[BOOK_STORE_PATH_MAX];
static bool s_save_failed;
static bool s_pending_invalidated;
static int64_t s_save_retry_ms;
static unsigned s_store_revision;
static bool s_scan_pending, s_resume_pending, s_toolbar, s_clear_confirm;
static char s_resume_path[BOOK_STORE_PATH_MAX], s_resume_name[256];
// AJie 直开：从首页/书架/微信读书打开的书，跳过官方书架和续读确认；离开阅读回到来源页。
// AJie direct open: books opened from home/shelf/WeRead skip the official shelf and resume prompt; leaving reading returns to the origin.
static char s_direct_path[BOOK_STORE_PATH_MAX];
static bool s_direct_mode;
void app_book_open_direct(const char* path);
static char s_message[128], s_storage[128], s_path[BOOK_STORE_PATH_MAX], s_title[128];
static char s_font_path[192];
char* s_text;
blk_t* s_blocks;
size_t s_block_count;
size_t s_text_len, s_chapter, s_page;
static bool s_image_open;
uint8_t* s_image_pixels;
static uint16_t s_image_width, s_image_height;
size_t s_image_block = SIZE_MAX;
static const char* s_image_error;
static char s_image_origin[224];
static uint32_t s_file_size;
static int s_px, s_unsaved;
static int64_t s_poll_ms, s_last_turn_ms, s_size_settle_ms, s_sensor_ms;
static bool s_shake_enabled, s_sensor_on;
static bool s_sensor_saved;
static sc7a20h_sensor_config_t s_sensor_config;
static book_shake_gate_t s_shake;
static EpdRect s_area;
static enum EpdDrawMode s_mode = MODE_GL16;
static bool s_full;
static bool s_reader_split;
static int s_pressed_control = -1;
static int64_t s_du_ms;
static unsigned s_du_count;
static EpdRect s_du_area;
// 先快后精：翻页先落黑白帧（DU），停手后再灰阶 GL16 细化。armed = 屏上是黑白页、等待细化；refined = 屏上现在是细化过的灰阶页。
// Quick-then-refine: a turn lands a binary frame (DU) first, a gray GL16 refinement follows once the reader rests.
// armed = the panel shows the binary page and awaits refinement; refined = the panel now shows the refined gray page.
#define REFINE_IDLE_MS 900
static bool s_refine_armed, s_refined;
static int64_t s_refine_ms;
static SemaphoreHandle_t s_draw_lock, s_prep_done;
TaskHandle_t s_prep_task;
static uint8_t* s_next_fb;
// 推屏前启动预渲染：冒烟测试里 60 次翻页出现过 1 次 epdiy 行缓冲欠载（E 级日志），默认关。/ Starting the preparation before the push: one epdiy line-buffer underrun (E log) appeared in 60 smoke-test turns, so it is off by default.
#ifndef AJIE_PREP_EARLY
#define AJIE_PREP_EARLY 0
#endif
static bool s_prep_early;  // 本次翻页已在推屏前启动下一页预渲染 / The next-page preparation was started before this turn's push
static int s_next_page = -1, s_prep_page = -1;
// A5：预渲染线程收到 s_prep_quit 后自己退出，退出前置 s_prep_exited。/ A5: the preparation task exits by itself on
// s_prep_quit and sets s_prep_exited just before.
static volatile bool s_prep_quit, s_prep_exited;
// AJie 阅读二期状态。/ AJie reading phase 2 state.
static bool s_touch_lock;               // 触摸已锁定 / Touch locked
static int64_t s_lock_hint_ms;          // 上次提示“已锁定”的时刻 / When the lock hint last showed
static int s_rot;                       // 实际屏幕方向 0..3（相对竖屏顺时针 90° 的倍数）/ Effective orientation 0..3
static aj_orient_t s_orient;            // 重力转屏去抖 / Gravity rotation debounce
static int64_t s_orient_ms;
static bool s_comic, s_comic_menu;      // 图片书模式 / 漫画菜单 / Picture-book mode / comic menu
static int s_comic_turns;
static char s_plan_line[48];            // 页脚的计划进度（主任务算好，预渲染只读）/ Footer plan line (main task computes)
// AJie 阅读增强状态。/ AJie reader extras state.
static char s_book_title[128];          // 书名（EPUB 书名或文件名）/ Book title (EPUB title or file name)
static bool s_stats_open;               // 已向统计报告开书 / A stats session is open
static int s_stats_pct;
static bool s_sheet, s_end_card;        // 阅读设置面板 / 读完卡片 / Settings sheet / end-of-book card
// 同步冲突提示复用读完卡片的状态（s_end_card 为真且 s_end_sync 为真）。/ The sync-conflict prompt reuses the end card state (s_end_card and s_end_sync).
static bool s_end_sync;
static size_t s_sync_ch;
static uint16_t s_sync_permille;
static int s_sync_pct;
static char s_sync_dev[32], s_sync_when[24];
static app_redraw_t sync_jump(app_ctx_t* ctx);
static bool s_tz_edit;                  // 面板里的点击分区编辑卡（s_sheet 为真时代替面板）/ Tap-zone editor shown in place of the sheet (s_sheet true)
static bool s_note_card;                // 注释（脚注）卡 / Footnote card
static char s_note_text[400];
// EPUB 章内注释：链接文字位置和目标锚点（来自 html_to_blocks，随章节载入/释放）。
// EPUB in-chapter notes: link text positions and target anchors (from html_to_blocks, loaded and freed with the chapter).
static fn_ref_t* s_fn_refs; static size_t s_fn_ref_count;
static fn_anchor_t* s_fn_anchors; static size_t s_fn_anchor_count;
static void fn_free(void) {
    free(s_fn_refs); s_fn_refs = NULL; s_fn_ref_count = 0;
    free(s_fn_anchors); s_fn_anchors = NULL; s_fn_anchor_count = 0;
    s_note_card = false;
}
static char s_next_path[BOOK_STORE_PATH_MAX], s_next_title[120];
static int s_auto_step;                 // 自动翻页档位 / Auto-turn step
static int64_t s_auto_last_ms;
static bool s_swallow;                  // 停自动翻页的那次触摸不再执行 / The touch that stopped auto turning does nothing else
static bool s_key2_toggled;             // 中键按下刚切过工具栏，长按要还原 / KEY2 press just toggled the toolbar; the hold undoes it
static char s_toast[80];
static int64_t s_toast_until_ms, s_clock_check_ms;
static int s_clock_min = -1;            // 状态行上画着的分钟 / Minute shown on the status line
static int64_t s_open_t0_us;             // 开书起点，首帧呈现后打总耗时 / Open start; total logged after the first paint
static bool s_shelf_scanned;            // 本次进页扫过书架（直开不扫，用到再扫）/ Shelf scanned this visit (direct open scans lazily)
static bool s_direct_failed;            // 进页时直开失败，下一轮带原因回来源页 / Direct open failed on entry; return with the reason next tick
static EpdRect s_layout_rect;           // 当前版面所用正文区 / Body rect of the current layout
static bool s_in_restore;               // 内存不足后正在恢复原章节 / Restoring the previous chapter after running out of memory
int s_predecode_page = -1;       // 已预解码过下一页插图的页 / Page whose next-page images were predecoded
// AJie 刷新改版：二值帧标记（说明见“阅读刷新与仿真翻页”小节）。/ AJie refresh revision: binary-frame flags (see the
// "reader refresh and page curl" section).
bool s_draw_gray;                // 本次 draw_reader 画了插图（保留灰阶）/ This draw_reader drew an illustration (keep grays)
static bool s_cur_gray, s_next_gray;    // 屏上页 / 预渲染页带插图 / The current / prepared page has illustrations
static void frame_binarize(uint8_t* dst, const uint8_t* src);
// 正文插图缓存：按块索引；只在主任务解码，预渲染缺图就不交付缓存帧。
// Inline image cache keyed by block; decoded on the main task only; preparation with a missing image delivers no frame.
img_slot_t s_img[BOOK_IMG_SLOTS];
uint32_t s_img_clock, s_img_draw_stamp;
bool s_prep_missing, s_image_borrowed;
// AJie 选词、划线、书摘、全书搜索的状态（说明见下方同名小节）。/ AJie selection, highlight, notes and search state (see the section below).
typedef struct {
    char text[AJ_HL_TEXT];
    char phon[96];
    char mean[400];
    char info[80];
    char input[AJ_HL_NOTE];
    char ctx[320];   // 选区所在的一句（卡片上没释义时显示，也给生词本当例句）/ The sentence around the selection
} sel_buf_t;
static sel_buf_t* s_selb;              // PSRAM
static bool s_sel, s_sel_drag, s_sel_word, s_sel_top;
static size_t s_sel_lo, s_sel_hi, s_sel_alo, s_sel_ahi;
static int s_sel_mark = -1;            // 选区压着的已有划线 / Existing highlight under the selection
static int s_sel_dict;                 // 0 不查 1 待查 2 查到 3 没查到 / 0 none 1 pending 2 found 3 not found
static bool s_sel_vocab;               // 选中的词已在生词本 / The selected word is already in the vocabulary book
static bool s_lex_ok;                  // 长按取词时词典已给出读音释义 / The lexicon gave a reading and meaning at the press
static size_t s_lex_lo, s_lex_hi;      // 那个词的范围 / Its range
static int64_t s_sel_draw_ms;
static int s_flash_ch = -1;            // 搜索命中反白（到下次翻页）/ Search hit inverted until the next turn
static size_t s_flash_lo, s_flash_hi, s_flash_page;
static aj_rm_input_mode_t s_input_mode;
static book_view_t s_input_parent;
static int s_input_target = -1;        // 批注写给哪条划线，-1 表示新划线 / Highlight being annotated, -1 for a new one
static int s_note_confirm = -1;        // 书摘列表里待确认删除的行 / Notes row waiting for a delete confirmation

static void sel_close(void);

static void render(app_ctx_t* ctx, uint8_t* fb);
static void draw_marks_overlay(uint8_t* fb, size_t page, bool live);
static bool overlay_live(void);
static void draw_find(app_ctx_t* ctx, uint8_t* fb);
static void scan_shelf(app_ctx_t* ctx);
static void free_book(void);
static void save_progress(void);
static void invalidate_prep(void);
static void set_toast(app_ctx_t* ctx, const char* msg);
static void sort_shelf(app_ctx_t* ctx);
static void draw_control(uint8_t* fb, EpdRect rect, const char* label, int id) {
    if (id == 112 && s_query[0]) {
        ui_fill_round_rect(fb, rect, UI_BTN_RADIUS, UI_GRAY_BLACK);
        ui_text_vc(fb, rect.x + rect.width / 2, rect.y + rect.height / 2,
                   UI_PX_BTN, label, EPD_DRAW_ALIGN_CENTER, true);
        return;
    }
    if (s_pressed_control == id) ui_draw_pressed_round_rect(fb, rect, UI_BTN_RADIUS);
    ui_draw_button(fb, rect, label, false);
}
// A5：递归互斥量——free_book 等可以在已持锁的路径（拔卡回调）里再上锁。/ A5: recursive mutex, so free_book and friends
// may lock again from paths that already hold it (the media-lost callback).
void lock_draw(void) { if (s_draw_lock) xSemaphoreTakeRecursive(s_draw_lock, portMAX_DELAY); }
void unlock_draw(void) { if (s_draw_lock) xSemaphoreGiveRecursive(s_draw_lock); }
/* ---- AJie 屏幕方向 / AJie orientation ----
 * s_rot：0 竖屏，1 顺时针 90°（epdiy 的 INVERTED_LANDSCAPE），2 倒置（PORTRAIT），3 逆时针 270°（LANDSCAPE）。
 * 只有正文、划线和简易页脚在旋转后的坐标里画；工具栏、面板、提示一律按竖屏画（转回竖着操作菜单）。
 * s_rot: 0 portrait, 1 is 90 degrees clockwise (epdiy INVERTED_LANDSCAPE), 2 inverted (PORTRAIT), 3 is 270
 * (LANDSCAPE). Only the body, highlights and a simple footer are drawn in rotated coordinates; the toolbar, sheets
 * and toasts stay portrait (turn the device back to use menus). */
static bool rotated(void) { return s_rot != 0 && !s_comic; }
static enum EpdRotation rot_epd(void) { return (enum EpdRotation)((3 - s_rot) & 3); }
static int view_w(void) { return rotated() && (s_rot & 1) ? UI_LOCK_HEIGHT : UI_LOCK_WIDTH; }
static int view_h(void) { return rotated() && (s_rot & 1) ? UI_LOCK_WIDTH : UI_LOCK_HEIGHT; }
// 竖屏逻辑坐标 → 旋转后的逻辑坐标（经过面板原生坐标换算）。/ Portrait logical point to rotated logical point via native.
static void map_point(int* x, int* y) {
    if (!rotated()) return;
    const int nx = *y, ny = UI_LOCK_WIDTH - 1 - *x;  // 倒置竖屏 → 原生 / Inverted portrait to native
    switch (rot_epd()) {
        case EPD_ROT_INVERTED_LANDSCAPE: *x = UI_LOCK_HEIGHT - 1 - nx; *y = UI_LOCK_WIDTH - 1 - ny; break;
        case EPD_ROT_LANDSCAPE: *x = nx; *y = ny; break;
        case EPD_ROT_PORTRAIT: *x = ny; *y = UI_LOCK_HEIGHT - 1 - nx; break;
        default: break;
    }
}
// 预渲染会临时切 epdiy 旋转（竖排旋转字、横屏正文），这时呈现前必须先收齐它。/ Preparation may switch the epdiy
// rotation (rotated glyphs, landscape bodies); then it must be joined before presenting.
static bool prep_rotates(void) { return rotated() || book_layout_vertical(); }
static size_t fb_bytes(void) { return (size_t)epd_width() * epd_height() / 2; }
// 旋转后差分列向32像素对齐，分界必须落在对齐边上才不会驱动进度条（aj_rx_footer_top 已对齐）。
// Rotated diff columns expand to 32 pixels; align the boundary so body updates cannot drive the track (aj_rx_footer_top is aligned).
// 页脚全关时正文一直排到屏底，整屏一起刷，不再分区。/ With the footer off the body runs to the bottom and the whole screen refreshes together.
static EpdRect reader_area(void) {
    if (!aj_rx_footer_on() || rotated()) return (EpdRect){0, 0, UI_LOCK_WIDTH, UI_LOCK_HEIGHT};
    return (EpdRect){0, 0, UI_LOCK_WIDTH, aj_rx_footer_top()};
}
static int header_top(void) { return ttf_font_is_builtin() ? 140 : 16; }
static EpdRect header_rect(void) {
    int m = aj_rx_margin_px();
    return (EpdRect){m, header_top(), UI_LOCK_WIDTH - 2 * m, 36};
}
EpdRect body_rect(void) {
    if (rotated()) {
        // 旋转后：整屏去掉页边和底部一行页脚。/ Rotated: the whole view minus margins and one footer line.
        const int m = aj_rx_margin_px();
        return (EpdRect){m, 28, view_w() - 2 * m, view_h() - 28 - 64};
    }
    int top = aj_rx_header_on() ? header_top() + 48 : ttf_font_is_builtin() ? 140 : 24;
    int m = aj_rx_margin_px();
    // 页脚贴底，正文紧接其上；页脚全关时排到距底约一个页边距。/ The footer hugs the bottom and the body sits right
    // above it; with the footer off the body runs to about one margin from the bottom.
    int bottom = aj_rx_body_bottom();
    // 上下边距：在页眉/页脚之外再让出额外的像素（“上下边距”设置）。/ Top/bottom margin: extra pixels beyond the header/footer ("top/bottom margin").
    const int tb = aj_rx_margin_tb_px();
    top += tb;
    bottom -= tb;
    if (bottom - top < 400) { top -= tb; bottom += tb; }  // 版心太矮就不加 / skip when the body would get too short
    return (EpdRect){m, top, UI_LOCK_WIDTH - 2 * m, bottom - top};
}
static bool rect_eq(EpdRect a, EpdRect b) { return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height; }
// 把阅读设置里的排版档位交给排版模块，下一次建版生效。/ Hand the typesetting prefs to layout for the next build.
static void apply_style(void) {
    const int em = aj_rx_indent_em();
    book_layout_style_t st = {(uint8_t)aj_rx_line_pct(), (uint8_t)aj_rx_para_pct(),
                              em > 0 ? BOOK_INDENT_ON : BOOK_INDENT_OFF,
                              (uint8_t)aj_more_vertical(), (uint8_t)(aj_more_gloss() && ajie_gloss_ready()),
                              (int8_t)aj_rx_track_px(), (uint8_t)aj_rx_justify(), (uint8_t)!aj_rx_kinsoku(), (uint8_t)aj_rx_hang(),
                              (uint8_t)aj_rx_autospace(), (uint8_t)aj_rx_autofmt(), (uint8_t)(em > 0 ? em + 1 : 0),
                              (uint8_t)!aj_rx_widow()};
    book_layout_set_style(&st);
}
// 内部 RAM 空闲/最大块与 PSRAM 空闲/最大块，供真机核对泄漏与碎片。
// Internal free/largest and PSRAM free/largest, to check leaks and fragmentation on the device.
void log_heap(const char* where) {
    ESP_LOGI("book", "reader heap %s: internal free=%u largest=%u psram free=%u largest=%u", where,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}
// 页脚区：从对齐的分界到屏底整条。/ Footer band: from the aligned split to the bottom edge, full width.
static EpdRect progress_rect(void) {
    if (rotated()) return (EpdRect){0, 0, UI_LOCK_WIDTH, UI_LOCK_HEIGHT};
    int top = aj_rx_footer_top();
    return (EpdRect){0, top, UI_LOCK_WIDTH, UI_LOCK_HEIGHT - top};
}
// 工具栏打开时右下角有回首页把手，页脚收到底栏左格的宽度里，进度条照常可点跳转。
// With the toolbar open the home handle sits bottom right, so the footer narrows to the bar's left cell; the track still seeks.
static EpdRect footer_fit(EpdRect r) {
    if (s_toolbar) { EpdRect b = ui_bar_rect(0, 1); r.x = b.x; r.width = b.width; }
    return r;
}
static EpdRect seek_rect(void) {
    EpdRect t = footer_fit(aj_rx_footer_track()), band = progress_rect();
    return (EpdRect){t.x, band.y, t.width, band.height};
}
static EpdRect row_rect(int row, bool toc) {
    if (toc) return aj_rx_list_row_rect(row);
    return (EpdRect){UI_MARGIN, 308 + row * (UI_BTN_H + UI_GAP), ui_content_width(), UI_BTN_H};
}
static int leaves(void) {
    int count = s_view == TOC ? (int)book_chapter_count() : s_view == BOOKMARKS ? ajie_bookmarks_count() :
                s_view == NOTES ? ajie_hl_count() : s_view == FIND ? ajie_find_count() : s_visible_count;
    int rows = IS_LIST(s_view) ? BOOK_TOC_ROWS : s_view == FIND ? AJ_RM_FIND_ROWS : BOOK_ROWS;
    return count ? 1 + (count - 1) / rows : 1;
}

// 截断必须停在UTF8字符边界。/ Truncation must stop at a UTF8 character boundary.
static void copy_text(char* dst, size_t cap, const char* src) {
    if (!cap) return;
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((unsigned char)src[n] & 0xc0) == 0x80) --n;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}
static void fit_text(char* text, int px, int width) {
    while (*text && ttf_text_width_px(px, text) > width) {
        size_t n = strlen(text) - 1;
        while (n && ((unsigned char)text[n] & 0xc0) == 0x80) --n;
        text[n] = 0;
    }
}
static uint32_t chapter_end(void) {
    return s_chapter + 1 < book_chapter_count()
        ? book_chapter_byte_offset(s_chapter + 1) : book_total_bytes();
}
static unsigned percent(size_t page) {
    uint32_t total = book_total_bytes();
    if (!total) return 0;
    if (book_layout_complete() && s_chapter + 1 == book_chapter_count() && page + 1 == book_layout_page_count()) return 100;
    uint32_t off = book_position_bytes(book_chapter_byte_offset(s_chapter), chapter_end(),
                                       book_layout_page_start_offset(page), s_text_len);
    return (unsigned)((uint64_t)off * 100 / total);
}
static pending_progress_t* pending_find(const char* path) {
    for (pending_progress_t* p = s_pending; p; p = p->next) if (!strcmp(p->path, path)) return p;
    return NULL;
}
static int layout_name(uint8_t* fb, const char* name, int y, bool draw);
static EpdRect manage_panel(void) {
    int height = layout_name(NULL, s_managed.name, 0, false) + 420;
    return (EpdRect){UI_MARGIN - 16, 190 + (876 - height) / 2, ui_content_width() + 32, height};
}
static EpdRect manage_rect(int index, int count) {
    EpdRect panel = manage_panel();
    return ui_row_rect(index, count, panel.y + panel.height - 94, 76);
}
static EpdRect batch_rect(int id) {
    if (id < 3) return ui_row_rect(id, 3, 978, 48);
    return ui_row_rect(id - 3, 2, 1038, 48);
}
static EpdRect search_rect(int id) {
    if (id < 40) {
        int width = (ui_content_width() - 54) / 10;
        return (EpdRect){UI_MARGIN + id % 10 * (width + 6), 388 + id / 10 * 100, width, 88};
    }
    if (id < 43) return ui_row_rect(id - 40, 3, 808, 80);
    return ui_bar_rect(id - 43, 2);
}
static size_t selected_count(void) {
    size_t selected = 0;
    for (int i = 0; i < s_count; ++i) if (s_shelf[i].selected) ++selected;
    return selected;
}
static void clear_selection(void) {
    for (int i = 0; i < s_count; ++i) s_shelf[i].selected = false;
}
static void toggle_selection(int index) {
    if (index >= 0 && index < s_visible_count) s_shelf[index].selected = !s_shelf[index].selected;
}
static void select_page(int page) {
    for (int i = page * BOOK_ROWS; i < s_visible_count && i < (page + 1) * BOOK_ROWS; ++i) s_shelf[i].selected = true;
}
static const char* search_keys(void) {
    return "1234567890" "qwertyuiop" "asdfghjkl-" "zxcvbnm._'";
}
static void search_begin(void) {
    s_search_parent = s_view;
    memcpy(s_search_draft, s_query, sizeof(s_query));
    s_view = SEARCH;
}
static void refresh_search_matches(void) {
    for (int i = 0; i < s_count; ++i)
        s_shelf[i].search_match = read_pico_search_match(s_shelf[i].name, s_query);
}
static void search_finish(app_ctx_t* ctx, bool apply) {
    s_view = s_search_parent;
    if (apply) {
        memcpy(s_query, s_search_draft, sizeof(s_query));
        refresh_search_matches();
        clear_selection();
        sort_shelf(ctx);
        s_batch_message[0] = 0;
    }
    memset(s_search_draft, 0, sizeof(s_search_draft));
}
static app_redraw_t search_action(app_ctx_t* ctx, int id) {
    size_t len = strlen(s_search_draft);
    if ((id >= 0 && id < 40) || id == 40) {
        if (len < sizeof(s_search_draft) - 1) {
            s_search_draft[len] = id == 40 ? ' ' : search_keys()[id];
            s_search_draft[len + 1] = 0;
        }
    } else if (id == 41 && len) s_search_draft[len - 1] = 0;
    else if (id == 42) s_search_draft[0] = 0;
    else if (id == 43 || id == 44) { search_finish(ctx, id == 44); return APP_REDRAW_PAGE; }
    return APP_REDRAW_AREA;
}
static bool pending_reserve(const char* path) {
    if (pending_find(path)) return true;
    pending_progress_t* p = heap_caps_malloc(sizeof(*p), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = malloc(sizeof(*p));
    if (!p) return false;
    memset(p, 0, sizeof(*p));
    copy_text(p->path, sizeof(p->path), path);
    // 阅读页内注册；传书 HTTP 尚未启动，退出后也不注销失败项。
    // Register in reading before transfer HTTP starts; failed records survive page exit.
    p->watch = book_progress_watch_create(path);
    if (!p->watch) { free(p); return false; }
    pending_progress_t** tail = &s_pending;
    while (*tail) tail = &(*tail)->next;
    *tail = p;
    return true;
}
static bool pending_restore(const char* path, uint32_t size, book_progress_t* out) {
    pending_progress_t* pending = pending_find(path);
    if (!pending || !pending->dirty || pending->value.file_size != size) return false;
    *out = pending->value;
    return true;
}
static void pending_discard(const char* path) {
    pending_progress_t** p = &s_pending;
    while (*p) {
        if (!strcmp((*p)->path, path)) {
            pending_progress_t* old = *p;
            *p = old->next;
            book_progress_watch_destroy(old->watch);
            free(old);
            break;
        }
        p = &(*p)->next;
    }
    s_save_failed = false;
    for (pending_progress_t* item = s_pending; item; item = item->next) if (item->dirty) s_save_failed = true;
}
static void pending_mark_latest(const char* path) {
    pending_progress_t** item = &s_pending;
    while (*item && strcmp((*item)->path, path)) item = &(*item)->next;
    if (*item) {
        pending_progress_t* current = *item;
        *item = current->next;
        current->next = NULL;
        pending_progress_t** tail = &s_pending;
        while (*tail) tail = &(*tail)->next;
        *tail = current;
    }
    copy_text(s_latest_path, sizeof(s_latest_path), path);
}
static void pending_drop_invalidated(void) {
    pending_progress_t* p = s_pending;
    while (p) {
        pending_progress_t* next = p->next;
        if (book_progress_watch_invalidated(p->watch)) {
            if (p->dirty) s_pending_invalidated = true;
            pending_discard(p->path);
        }
        p = next;
    }
}
static delete_retry_t* delete_retry_find(const char* path) {
    for (delete_retry_t* p = s_delete_retries; p; p = p->next)
        if (!strcmp(p->entry.path, path)) return p;
    return NULL;
}
static bool pending_flush(pending_progress_t* p) {
    if (!p->dirty) return true;
    if (!p->progress_saved) {
        if (book_progress_save(p->path, &p->value) != ESP_OK) return false;
        p->progress_saved = true;
    }
    if (!strcmp(p->path, s_latest_path) && book_progress_set_last_path(p->path) != ESP_OK) return false;
    p->dirty = false;
    return true;
}
static void retry_progress(void) {
    s_save_failed = false;
    bool had_dirty = false;
    pending_progress_t* p = s_pending;
    while (p) {
        pending_progress_t* next = p->next;
        bool dirty = p->dirty;
        had_dirty |= dirty;
        if (s_text && !strcmp(p->path, s_path)) { p = next; continue; }
        if (!pending_flush(p)) s_save_failed = true;
        else if (strcmp(p->path, s_path)) pending_discard(p->path);
        else if (dirty) s_unsaved = 0;
        p = next;
    }
    if (s_text && (s_unsaved || had_dirty)) save_progress();
    s_save_failed = false;
    for (pending_progress_t* item = s_pending; item; item = item->next) if (item->dirty) s_save_failed = true;
}

/* ---- 管理详情 / Management details ---- */
static int layout_name(uint8_t* fb, const char* name, int y, bool draw) {
    const char* at = name;
    while (*at) {
        char line[256];
        size_t used = 0;
        while (at[used]) {
            unsigned char first = (unsigned char)at[used];
            size_t n = first < 0x80 ? 1 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
            size_t remain = strlen(at + used);
            if (n > remain) n = 1;
            if (used + n >= sizeof(line)) break;
            memcpy(line + used, at + used, n);
            line[used + n] = 0;
            if (ttf_text_width_px(UI_PX_CAPTION, line) > ui_content_width() && used) break;
            used += n;
        }
        if (!used) break;
        line[used] = 0;
        if (draw) ui_text(fb, UI_MARGIN, y, UI_PX_CAPTION, line, EPD_DRAW_ALIGN_LEFT, false);
        y += 36;
        at += used;
    }
    return y;
}
static int draw_wrapped_name(uint8_t* fb, const char* name, int y) {
    return layout_name(fb, name, y, true);
}
static void draw_manage(uint8_t* fb) {
    EpdRect panel = manage_panel();
    ui_fill_round_rect(fb, panel, UI_BTN_RADIUS, UI_GRAY_WHITE);
    ui_draw_round_rect(fb, panel, UI_BTN_RADIUS, UI_GRAY_BLACK);
    ui_text(fb, UI_MARGIN, panel.y + 18, UI_PX_BODY,
            s_clear_confirm ? (s_delete_confirm ? "确认删除文件？" : "确认清除进度？") : "图书详情", EPD_DRAW_ALIGN_LEFT, false);
    int y = draw_wrapped_name(fb, s_managed.name, panel.y + 74) + 12;
    char info[96];
    snprintf(info, sizeof(info), "%s · %s · %.2f MB", s_managed.is_flash ? "内置存储" : "TF 卡",
             strrchr(s_managed.name, '.') ? strrchr(s_managed.name, '.') + 1 : "", s_managed.size / 1048576.0);
    ui_text(fb, UI_MARGIN, y, UI_PX_CAPTION, info, EPD_DRAW_ALIGN_LEFT, false);
    snprintf(info, sizeof(info), s_managed.has_progress ? "阅读进度 %u%%" : "尚无阅读进度", s_managed.pct);
    ui_text(fb, UI_MARGIN, y + 44, UI_PX_CAPTION, info, EPD_DRAW_ALIGN_LEFT, false);
    ui_text(fb, UI_MARGIN, y + 88, UI_PX_CAPTION, s_managed.is_flash ? "/flash/books" : "/sdcard/books", EPD_DRAW_ALIGN_LEFT, false);
    if (s_manage_message[0]) ui_text(fb, UI_MARGIN, panel.y + panel.height - 198, UI_PX_CAPTION, s_manage_message, EPD_DRAW_ALIGN_LEFT, false);
    if (s_clear_confirm) {
        ui_text(fb, UI_MARGIN, panel.y + panel.height - 142, UI_PX_CAPTION, s_delete_confirm ? "删除后文件无法恢复" : "仅清阅读进度，保留图书文件", EPD_DRAW_ALIGN_LEFT, false);
        draw_control(fb, manage_rect(0, 2), "取消", 300);
        draw_control(fb, manage_rect(1, 2), s_delete_confirm ? "确认删除" : "确认清除", 301);
    } else if (s_file_removed) {
        draw_control(fb, manage_rect(0, 2), "关闭", 400);
        draw_control(fb, manage_rect(1, 2), "重试清理", 403);
    } else {
        draw_control(fb, manage_rect(0, 3), "关闭", 400);
        draw_control(fb, manage_rect(1, 3), "清进度", 401);
        draw_control(fb, manage_rect(2, 3), "删除文件", 402);
    }
}
static void draw_search(uint8_t* fb) {
    ui_clear_page(fb);
    ui_draw_header(fb, "搜索图书", "输入拼音首字母、完整拼音或英文");
    EpdRect field = {UI_MARGIN, 200, ui_content_width(), 88};
    ui_draw_round_rect(fb, field, UI_BTN_RADIUS, UI_GRAY_BLACK);
    const char* tail = s_search_draft;
    while (*tail && ttf_text_width_px(UI_PX_BODY, tail) > field.width - 2 * UI_PAD) ++tail;
    ui_text_vc(fb, field.x + UI_PAD, field.y + field.height / 2, UI_PX_BODY, tail, EPD_DRAW_ALIGN_LEFT, false);
    char count[48];
    snprintf(count, sizeof(count), "%u/64 · 清空后应用可显示全部", (unsigned)strlen(s_search_draft));
    ui_text(fb, UI_MARGIN, 310, UI_PX_CAPTION, count, EPD_DRAW_ALIGN_LEFT, false);
    const char* keys = search_keys();
    for (int i = 0; i < 40; ++i) {
        char label[2] = {keys[i], 0};
        draw_control(fb, search_rect(i), label, 500 + i);
    }
    draw_control(fb, search_rect(40), "空格", 540);
    draw_control(fb, search_rect(41), "退格", 541);
    draw_control(fb, search_rect(42), "清空", 542);
    ui_text(fb, UI_MARGIN, 938, UI_PX_CAPTION, "应用清除勾选 · KEY1 取消", EPD_DRAW_ALIGN_LEFT, false);
    draw_control(fb, search_rect(43), "取消", 543);
    draw_control(fb, search_rect(44), "应用", 544);
    ui_draw_menu_handle(fb, false);
}
static void draw_batch_confirmation(uint8_t* fb) {
    if (!s_batch_confirm) return;
    EpdRect panel = {UI_MARGIN - 12, 410, ui_content_width() + 24, 330};
    ui_fill_round_rect(fb, panel, UI_BTN_RADIUS, UI_GRAY_WHITE);
    ui_draw_round_rect(fb, panel, UI_BTN_RADIUS, UI_GRAY_BLACK);
    char title[96];
    snprintf(title, sizeof(title), "%s %u 本图书？", s_batch_delete ? "删除" : "清除进度：", (unsigned)selected_count());
    ui_text(fb, UI_MARGIN, 438, UI_PX_BODY, title, EPD_DRAW_ALIGN_LEFT, false);
    ui_text(fb, UI_MARGIN, 508, UI_PX_CAPTION, s_batch_delete ? "删除文件不可撤销，失败项可重试" : "仅清阅读进度，所有文件保留", EPD_DRAW_ALIGN_LEFT, false);
    draw_control(fb, ui_row_rect(0, 2, 620, UI_BTN_H), "取消", 600);
    draw_control(fb, ui_row_rect(1, 2, 620, UI_BTN_H), "确认", 601);
}
// 图片书进度：章节字段记页号，大小字段记 book_comic_size_key。/ Picture-book progress: the chapter field holds the page
// and the size field book_comic_size_key.
static void comic_save(void) {
    if (!s_comic || !s_path[0] || !aj_cm_active()) return;
    book_progress_t p = {.file_size = s_file_size, .chapter = (uint16_t)aj_cm_page(), .byte_off = 0,
                         .px = (uint8_t)s_px, .pct = (uint8_t)aj_cm_pct(), .last_open_s = 0};
    s_stats_pct = p.pct;
    s_save_failed = book_progress_save(s_path, &p) != ESP_OK || book_progress_set_last_path(s_path) != ESP_OK;
}
static void save_progress(void) {
    if (s_comic) { comic_save(); return; }
    if (!s_text || !s_path[0] || !book_layout_page_count()) return;
    bool was_failed = s_save_failed;
    pending_progress_t* pending = pending_find(s_path);
    if (!pending) { s_save_failed = true; return; }
    book_progress_t p = {
        .file_size = s_file_size, .chapter = (uint16_t)s_chapter,
        .byte_off = (uint32_t)book_layout_page_start_offset(s_page),
        .px = (uint8_t)s_px, .pct = (uint8_t)percent(s_page),
        .last_open_s = 0,
    };
    s_stats_pct = p.pct;
    if (!pending->dirty || pending->value.file_size != p.file_size || pending->value.chapter != p.chapter ||
        pending->value.byte_off != p.byte_off || pending->value.px != p.px || pending->value.pct != p.pct) {
        pending->value = p;
        pending->progress_saved = false;
    }
    pending->dirty = true;
    if (pending_flush(pending)) {
        s_unsaved = 0;
        s_save_failed = false;
        for (pending_progress_t* item = s_pending; item; item = item->next) if (item->dirty) s_save_failed = true;
    }
    else { if (!s_unsaved) s_unsaved = 1; s_save_failed = true; }
    if (was_failed != s_save_failed) invalidate_prep();
}
static void invalidate_prep(void) { s_next_page = s_prep_page = -1; }
static void free_image(void) {
    // 借自正文缓存的像素归缓存所有。/ Pixels borrowed from the inline cache belong to the cache.
    if (!s_image_borrowed) free(s_image_pixels);
    s_image_pixels = NULL; s_image_borrowed = false;
    s_image_width = s_image_height = 0;
    s_image_block = SIZE_MAX; s_image_open = false;
    s_image_error = NULL; s_image_origin[0] = 0;
}
static app_redraw_t close_image(void) {
    s_image_open = false;
    // 借来的像素可能随后被缓存淘汰，回正文就放手。/ Borrowed pixels may be evicted later; let go when returning.
    if (s_image_borrowed) { s_image_pixels = NULL; s_image_borrowed = false; s_image_block = SIZE_MAX; }
    invalidate_prep();
    return APP_REDRAW_PAGE;
}

/* ---- 绘制与预渲染 / Drawing and preparation ---- */
// 第 page 页在章内覆盖的字节区间（书签按页首偏移落在哪页来认）。
// Byte span of a page in the chapter (a bookmark belongs to the page containing its offset).
static void page_span(size_t page, uint32_t* lo, uint32_t* hi) {
    *lo = (uint32_t)book_layout_page_start_offset(page);
    if (page + 1 >= book_layout_page_count() && book_layout_complete()) *hi = UINT32_MAX;
    else *hi = (uint32_t)book_layout_page_start_offset(page + 1);
}
static bool page_bookmarked(size_t page) {
    if (!s_text || page >= book_layout_page_count()) return false;
    uint32_t lo, hi;
    page_span(page, &lo, &hi);
    return ajie_bookmarks_find((uint16_t)s_chapter, lo, hi) >= 0;
}
// 翻页速度（秒/页）的滑动平均：只用 3~180 s 的间隔（太短是连翻，太长是放下书）。剩余时间据此估算。
// Moving average of seconds per page: only gaps of 3-180 s count (shorter is skimming, longer is a put-down book). Remaining time uses it.
static float s_sec_per_page = 45.0f;
static void note_page_gap(int64_t now_ms, int64_t last_ms) {
    if (last_ms <= 0) return;
    const float dt = (float)(now_ms - last_ms) / 1000.0f;
    if (dt >= 3.0f && dt <= 180.0f) s_sec_per_page = s_sec_per_page * 0.7f + dt * 0.3f;
}
static void remain_estimate(size_t page, aj_rx_state_t* st) {
    st->remain_pages = st->remain_ch_min = st->remain_book_min = -1;
    if (!book_layout_complete()) return;
    const int total = (int)book_layout_page_count();
    const int left = total - (int)page - 1;
    if (left < 0) return;
    st->remain_pages = left;
    st->remain_ch_min = (int)((left * s_sec_per_page + 59.0f) / 60.0f);
    // 全书：先用统计里这本书的平均速度（读过 5 分钟以上），否则用“本章页数 × 剩余章数”粗估。
    // Whole book: the stats' average speed for this book (over 5 minutes read), else a rough "chapter pages x chapters left".
    int mins = -1;
    if (s_latest_path[0]) mins = ajie_stats_book_eta_min(ajie_stats_book_find(ajie_stats_path_hash(s_latest_path)));
    if (mins < 0) {
        const int chapters_left = (int)book_chapter_count() - (int)s_chapter - 1;
        const float pages = (float)left + (chapters_left > 0 ? (float)chapters_left * (float)total : 0.0f);
        mins = (int)((pages * s_sec_per_page + 59.0f) / 60.0f);
    }
    st->remain_book_min = mins;
}
static void reader_state(aj_rx_state_t* st, size_t page) {
    *st = (aj_rx_state_t){
        .book_title = s_book_title, .chapter_title = s_title,
        .page = (int)page, .pages = (int)book_layout_page_count(), .pages_final = book_layout_complete(),
        .pct = (int)percent(page), .px = s_px, .bookmarked = page_bookmarked(page),
        .auto_step = s_auto_step, .shake = s_shake_enabled, .direct = s_direct_mode, .save_failed = s_save_failed,
        .plan = s_plan_line[0] ? s_plan_line : NULL,
    };
    remain_estimate(page, st);
}
static int clock_minute(void) {
    int y, mo, d, wd, h, mi;
    return aj_local_time(&y, &mo, &d, &wd, &h, &mi) ? h * 60 + mi : -1;
}
// live=false 用于预渲染下一页：不画提示条、设置面板和读完卡片。
// live=false is for preparing the next page: no toast, settings sheet or end-of-book card.
// 阅读时一律隐藏底栏回首页把手（中键就是回首页），也关掉它的触摸命中，底部点按照常翻页；只有工具栏打开时才显示。
// While reading the home handle is always hidden (the middle key goes home) and its touch hit is off, so taps at the
// bottom turn pages; it shows only with the toolbar open.
static bool handle_visible(void) {
    return !(s_view == READING && (s_text || s_comic) && !s_image_open && !s_toolbar && !s_comic_menu);
}
// 锁定触摸时左上角的小锁。/ The small lock at the top left while touch is locked.
static void draw_lock_mark(uint8_t* fb) {
    if (!s_touch_lock) return;
    aj_fill(fb, (EpdRect){8, 8, 48, 48}, AJ_INK);
    aj_icon(fb, 14, 14, AJ_ICON_LOCK, 36, AJ_WHITE, AJ_INK);
}
// 旋转后的简易页脚：左章节名（或计划），右页码与百分比。/ Rotated simple footer: chapter (or plan) left, page and percent right.
static void draw_rotated_footer(uint8_t* fb, const aj_rx_state_t* st) {
    const int m = aj_rx_margin_px(), y = view_h() - 22, px = 24;
    char right[40];
    if (st->pages_final) snprintf(right, sizeof(right), "%d/%d  %d%%", st->page + 1, st->pages, st->pct);
    else snprintf(right, sizeof(right), "%d/…  %d%%", st->page + 1, st->pct);
    const int rw = ttf_text_width_px(px, right);
    ttf_draw_text_px(fb, view_w() - m - rw, y, px, right, EPD_DRAW_ALIGN_LEFT, 0, 15);
    char left[128];
    copy_text(left, sizeof(left), st->plan ? st->plan : st->chapter_title ? st->chapter_title : "");
    fit_text(left, px, view_w() - 2 * m - rw - 24);
    ttf_draw_text_px(fb, m, y, px, left, EPD_DRAW_ALIGN_LEFT, 0, 15);
    epd_fill_rect((EpdRect){m, y - 34, (view_w() - 2 * m) * st->pct / 100, 3}, 0, fb);
}
static void sync_handle(void) { ui_menu_handle_set_enabled(handle_visible()); }
// 清晰文字/极速：整帧按阈值成纯黑白（没画插图时），DU 一步就是最终画面。字体层的二值渲染接口就绪后可换成从字形起就二值。
// Crisp text / fast: threshold the whole frame to pure black and white (when no illustration was drawn) so one DU is
// final. Once the font layer offers binary rendering this can start from binary glyphs instead.
static void draw_reader_body(uint8_t* fb, size_t page, bool live);
// 正文字形渲染方式跟随阅读刷新：清晰文字/极速从字形起就是纯黑白（字体层阈值 + 轻度加粗），比整帧阈值更干净；
// 其他方式用“文字清晰度”设置。只在变化时设置，避免反复作废字形缓存。
// Body glyph rendering follows the reading refresh: crisp text / fast render binary glyphs at the font layer (threshold
// plus slight embolden), cleaner than thresholding the frame; other modes use the text-clarity setting. Set on change only.
// rd4：清晰文字不再用系统的“纯黑白”预设（0.25 px 加粗 + 阈值 112），而用阅读专用的“0.10 px 加粗 + 阈值 144”。
// 主机对比（tools/ttf_bw_preview，36–48 px 正文字号，两种字体）：旧参数墨量比真实轮廓多约 38%（比灰阶多约 30%），
// 字形发胖、台阶更显，感知误差约 20；新参数墨量与灰阶相当（约 1.02），感知误差约 11，细笔画仍连通。
// 4× 超采样 / 几何膨胀 / 自适应阈值 / 边缘抖动都试过，不如“调准字重”有效（stb 的覆盖率本来就是精确面积）。
// rd4: crisp text no longer uses the system "binary" preset (0.25 px embolden, threshold 112) but a reading tone of
// 0.10 px embolden with threshold 144. Host comparison (tools/ttf_bw_preview, 36-48 px body sizes, two fonts): the old
// one inks about 38% more than the true outline (about 30% more than gray), so glyphs swell and the steps show more,
// perceptual error about 20; the new one matches the gray weight (about 1.02) at an error of about 11, and thin
// strokes stay connected. 4x supersampling, geometric dilation, adaptive thresholds and edge dithering were all tried
// and help less than getting the weight right (stb coverage is already the exact area).
static const ttf_tone_t k_crisp_tone = {0, 255, 100, 10, 144, true};
// 按字体层的当前状态比较（不缓存）：主循环在“文字清晰度”变化时会改阅读槽，缓存会让这里以为没变。自定义参数只有
// 这里会设，所以“当前是自定义”就等于“已是清晰文字参数”。两边没变化时都是空操作，不会作废字形缓存。
// Compare against the font layer's state (no cache): the loop rewrites the reading slot when text clarity changes,
// which a cache here would miss. Only this code sets a custom tone, so "custom" means "already the crisp tone". Both
// branches are no-ops when nothing changed, so the glyph cache is not invalidated.
static void sync_body_render_mode(void) {
    // AJie“字重”：在清晰文字参数或文字清晰度预设上再加一点加粗（px×100），只在变化时设置，避免作废字形缓存。
    // AJie "weight": extra embolden (px x100) on top of the crisp tone or the text-clarity preset; set on change only so the glyph cache stays.
    static int s_applied = -1;  // 上次设置的 (模式 << 8 | 额外加粗) / last applied (mode << 8 | extra embolden)
    const int add = aj_rx_weight_add();
    if (aj_rx_refresh_binary()) {
        const int key = (int)TTF_RENDER_COUNT << 8 | add;
        if (add == 0) {
            if (ttf_get_render_mode(TTF_SLOT_READ) != TTF_RENDER_COUNT || s_applied != key) {
                ttf_set_render_tone(TTF_SLOT_READ, &k_crisp_tone);
                s_applied = key;
            }
        } else if (ttf_get_render_mode(TTF_SLOT_READ) != TTF_RENDER_COUNT || s_applied != key) {
            ttf_tone_t t = k_crisp_tone;
            t.embolden_x100 = (uint8_t)(t.embolden_x100 + add > 60 ? 60 : t.embolden_x100 + add);
            ttf_set_render_tone(TTF_SLOT_READ, &t);
            s_applied = key;
        }
        return;
    }
    const int want = ajie_prefs_text_clarity();
    if (want >= 0 && want < (int)TTF_RENDER_COUNT) {
        if (add == 0) {
            ttf_set_render_mode(TTF_SLOT_READ, (ttf_render_mode_t)want);
            s_applied = -1;
        } else {
            const int key = want << 8 | add;
            if (ttf_get_render_mode(TTF_SLOT_READ) != TTF_RENDER_COUNT || s_applied != key) {
                ttf_tone_t t;
                ttf_tone_preset((ttf_render_mode_t)want, &t);
                t.embolden_x100 = (uint8_t)(t.embolden_x100 + add > 60 ? 60 : t.embolden_x100 + add);
                ttf_set_render_tone(TTF_SLOT_READ, &t);
                s_applied = key;
            }
        }
    }
}

static void draw_reader(uint8_t* fb, size_t page, bool live) {
    s_draw_gray = false;
    sync_body_render_mode();
    draw_reader_body(fb, page, live);
    if (aj_rx_refresh_binary() && !s_draw_gray) frame_binarize(fb, fb);
}
// 细化用：同一页按“文字清晰度”设置的灰阶字重画一遍（不二值化），画完把阅读槽字调还回清晰文字参数，免得预渲染线程用错。
// For refinement: the same page drawn once more with the gray tone of the text-clarity setting (not binarized); the
// reading slot's tone goes back to the crisp parameters afterwards so the preparation task never draws with the wrong one.
static bool draw_reader_gray(uint8_t* fb, size_t page) {
    const int want = ajie_prefs_text_clarity();
    if (want < 0 || want >= (int)TTF_RENDER_BW) return false;  // 纯黑白设置没有灰阶可细化 / The binary setting has no gray to refine to
    s_draw_gray = false;
    ttf_set_render_mode(TTF_SLOT_READ, (ttf_render_mode_t)want);
    draw_reader_body(fb, page, true);
    sync_body_render_mode();
    return true;
}
static void draw_reader_body(uint8_t* fb, size_t page, bool live) {
    ui_clear_page(fb);
    s_img_draw_stamp = ++s_img_clock;
    // 阅读背景（边框）要在正文之前画。/ The reading background (border) goes down before the body.
    if (!rotated()) aj_rx_bg_pre(fb, UI_LOCK_WIDTH, UI_LOCK_HEIGHT);
    if (rotated()) {
        // 正文、划线和页脚在旋转后的坐标里画，画完马上转回竖屏。/ Body, highlights and footer in rotated coordinates,
        // switching back to portrait right after.
        const enum EpdRotation r0 = epd_get_rotation();
        epd_set_rotation(rot_epd());
        aj_rx_bg_pre(fb, view_w(), view_h());
        book_layout_draw_page(fb, page, body_rect(), s_px);
        draw_marks_overlay(fb, page, false);
        aj_rx_state_t rst;
        reader_state(&rst, page);
        draw_rotated_footer(fb, &rst);
        aj_rx_bg_post(fb, view_w(), view_h());
        epd_set_rotation(r0);
        if (s_toolbar) aj_rx_draw_toolbar(fb, &rst);
        if (live) {
            s_clock_min = clock_minute();
            if (s_sheet) { if (s_tz_edit) aj_rx_tz_draw(fb); else aj_rx_draw_sheet(fb); }
            if (s_end_card) {
                if (s_end_sync) aj_rx_draw_sync(fb, s_book_title, s_sync_dev, s_sync_pct, s_sync_when, (int)percent(s_page));
                else aj_rx_draw_end(fb, s_book_title, s_next_path[0] ? s_next_title : NULL, s_direct_mode);
            }
            if (s_toast[0]) aj_rx_draw_toast(fb, s_toast);
        }
        if (s_toolbar) ui_draw_menu_handle(fb, false);
        draw_lock_mark(fb);
        return;
    }
    book_layout_draw_page(fb, page, body_rect(), s_px);
    // 辅助线要在别的东西画上去之前扫正文。/ Guide lines scan the body before anything else is drawn.
    if (!book_layout_vertical()) aj_rx_draw_guides(fb, body_rect(), s_px, aj_rx_guide());
    // 划线、搜索反白和选词（卡片最后画在最上层，见下）。/ Highlights, search inversion and selection (the card goes on top below).
    draw_marks_overlay(fb, page, false);
    if (ttf_font_is_builtin()) {
        aj_text_t(fb, UI_MARGIN, 14, AJ_PX_TINY, "内建字体缺字，请选择 TF 卡字体", true, AJ_T_INK, 15);
        aj_button(fb, (EpdRect){UI_MARGIN, 52, ui_content_width(), 72}, "打开字体页", false);
    }
    aj_rx_state_t st;
    reader_state(&st, page);
    if (st.bookmarked) aj_rx_draw_ribbon(fb);
    if (aj_rx_header_on()) aj_rx_draw_header(fb, header_rect(), &st);
    // 页脚：细进度轨 + 状态行，白底黑线，贴底且与正文页边对齐；各项可关，全关即沉浸。
    // Footer: thin progress track plus the status line, black on white, hugging the bottom and aligned with the body
    // margins; each item can be off, all off is immersive.
    const uint8_t mask = aj_rx_status_mask();
    if (mask & AJ_RX_ST_BAR) {
        EpdRect track = footer_fit(aj_rx_footer_track());
        const int ty = track.y;
        aj_fill(fb, (EpdRect){track.x, ty + 3, track.width, 2}, AJ_INK);
        size_t chapters = book_chapter_count();
        if (chapters <= 40 && book_total_bytes()) {
            for (size_t i = 1; i < chapters; ++i) {
                int x = track.x + (uint64_t)book_chapter_byte_offset(i) * track.width / book_total_bytes();
                aj_fill(fb, (EpdRect){x, ty - 3, 2, 14}, AJ_INK);
            }
        }
        aj_fill(fb, (EpdRect){track.x, ty, track.width * st.pct / 100, 8}, AJ_INK);
    }
    if (mask & (AJ_RX_ST_FOOTER & ~AJ_RX_ST_BAR)) aj_rx_draw_status(fb, footer_fit(aj_rx_footer_line()), &st);
    // 方格十字最后画，只落在四周全白的地方（不碰字）。/ Grid crosses last, only where everything around is white (never on text).
    aj_rx_bg_post(fb, UI_LOCK_WIDTH, UI_LOCK_HEIGHT);
    if (s_toolbar) aj_rx_draw_toolbar(fb, &st);
    if (live) {
        s_clock_min = clock_minute();
        if (overlay_live()) draw_marks_overlay(fb, page, true);
        if (s_note_card) aj_rx_draw_note(fb, s_note_text);
        if (s_sheet) { if (s_tz_edit) aj_rx_tz_draw(fb); else aj_rx_draw_sheet(fb); }
        if (s_end_card) {
            if (s_end_sync) aj_rx_draw_sync(fb, s_book_title, s_sync_dev, s_sync_pct, s_sync_when, (int)percent(s_page));
            else aj_rx_draw_end(fb, s_book_title, s_next_path[0] ? s_next_title : NULL, s_direct_mode);
        }
        if (s_toast[0]) aj_rx_draw_toast(fb, s_toast);
    }
    if (s_toolbar) ui_draw_menu_handle(fb, false);
    draw_lock_mark(fb);
}
// A5：收到退出请求就自己退出；退出前不再碰任何共享对象，删除者看到 s_prep_exited 才删信号量。
// A5: exit on request by itself; after setting s_prep_exited it touches nothing shared, so the deleter may then
// delete the semaphores.
static void prep_task(void* arg) {
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (s_prep_quit) break;
        lock_draw();
        if (!s_prep_quit && s_prep_page >= 0 && s_text && s_next_fb) {
            s_prep_missing = false;
            draw_reader(s_next_fb, (size_t)s_prep_page, false);
            // 缺了没解码的插图就不交付，翻到时主任务现画。/ A frame missing an undecoded image is not delivered; the main task draws it on the turn.
            if (!s_prep_missing) { s_next_page = s_prep_page; s_next_gray = s_draw_gray; }
        }
        unlock_draw();
        xSemaphoreGive(s_prep_done);
    }
    s_prep_exited = true;
    vTaskDelete(NULL);
}
/* ---- AJie 后台排版 / AJie background layout ----
 * 以前翻到已排版页的尽头才在主线程里同步排 2 页（约 0.5~1 s，期间按键和触摸都没反应）；主循环空闲时的 on_tick 排版也一次占住
 * 绘制锁一整段。现在有一个低优先级线程在后台一页一页往前排，始终领先当前页 LAYOUT_LEAD 页；每排一页持锁一次，主线程等锁最多
 * 一页的排版时间。遇到还没探测的插图或释义行，后台停下，由主线程的老路径处理；主线程的同步排版只在后台没跟上时兜底。
 * Layout used to extend synchronously on the main task when a turn ran past the laid-out pages (about 0.5-1 s of dead
 * input), and the idle tick extension held the draw lock for a whole stretch. A low-priority task now lays pages out
 * ahead of the reader, always LAYOUT_LEAD pages ahead of the current page, taking the lock for one page at a time; the
 * main task waits at most one page of layout. At an unprobed illustration or gloss rows it stops and the main task's old
 * path takes over; the main task's synchronous layout is only a fallback when the background task falls behind. */
#define LAYOUT_LEAD 10
static TaskHandle_t s_lay_task;
static volatile bool s_lay_quit, s_lay_exited;
static void layout_task(void* arg) {
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(12));
        if (s_lay_quit) break;
        // 先不持锁粗看一眼，没活就接着睡。/ A cheap look without the lock first; sleep on when there is nothing to do.
        if (s_view != READING || !s_text || s_comic || book_layout_complete() ||
            book_layout_page_count() >= s_page + 1 + LAYOUT_LEAD)
            continue;
        lock_draw();
        int r = 1;
        if (!s_lay_quit && s_view == READING && s_text && !s_comic && !book_layout_complete() &&
            book_layout_page_count() < s_page + 1 + LAYOUT_LEAD)
            r = book_layout_extend_bg(1);
        unlock_draw();
        if (r <= 0) vTaskDelay(pdMS_TO_TICKS(r < 0 ? 500 : 150));  // 需要主线程 / 出错：缓一缓 / needs the main task or failed: back off
        else taskYIELD();
    }
    s_lay_exited = true;
    vTaskDelete(NULL);
}
static void layout_task_stop(void) {
    if (!s_lay_task) return;
    s_lay_quit = true;
    for (int i = 0; i < 300 && !s_lay_exited; ++i) vTaskDelay(pdMS_TO_TICKS(10));
    if (!s_lay_exited) ESP_LOGE(TAG, "book_layout task did not exit");
    s_lay_task = NULL;
}
static void layout_task_start(void) {
    if (s_lay_task) return;
    s_lay_quit = s_lay_exited = false;
    if (xTaskCreatePinnedToCore(layout_task, "book_layout", 5 * 1024, NULL, 2, &s_lay_task, 1) != pdPASS) s_lay_task = NULL;
}
// A5：让预渲染线程安全退出并等它结束（最多约 3 秒）。持锁确认它没在画，再通知退出。
// A5: stop the preparation task safely and wait for it (about 3 s at most). Taking the lock proves it is not
// drawing; then ask it to quit.
static void prep_stop(void) {
    layout_task_stop();
    if (!s_prep_task) return;
    lock_draw();
    s_prep_quit = true;
    s_prep_page = -1;
    unlock_draw();
    xTaskNotifyGive(s_prep_task);
    for (int i = 0; i < 300 && !s_prep_exited; ++i) vTaskDelay(pdMS_TO_TICKS(10));
    if (!s_prep_exited) ESP_LOGE(TAG, "book_prep did not exit");
    s_prep_task = NULL;
}
static void ensure_prep(void) {
    if (!s_draw_lock) s_draw_lock = xSemaphoreCreateRecursiveMutex();
    if (s_draw_lock) layout_task_start();
    if (!s_prep_done) s_prep_done = xSemaphoreCreateBinary();
    if (!s_next_fb) s_next_fb = heap_caps_aligned_alloc(16, fb_bytes(), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_prep_task && s_draw_lock && s_prep_done && s_next_fb) {
        s_prep_quit = s_prep_exited = false;
        if (xTaskCreatePinnedToCore(prep_task, "book_prep", 8 * 1024, NULL, 3, &s_prep_task, 1) != pdPASS)
            s_prep_task = NULL;
    }
}
static bool kick_prep(void) {
    if (!s_prep_task || s_view != READING || s_image_open || s_toolbar || s_clear_confirm || s_sheet || s_end_card || overlay_live() ||
        s_page + 1 >= book_layout_page_count() || s_next_page == (int)s_page + 1) return false;
    s_prep_page = (int)s_page + 1;
    xSemaphoreTake(s_prep_done, 0);
    xTaskNotifyGive(s_prep_task);
    return true;
}
static void draw_image(uint8_t* fb) {
    ui_clear_page(fb);
    bool title_image = s_image_block < s_block_count && s_blocks[s_image_block].image_title;
    ui_draw_header(fb, s_image_error ? "图片未加载" : title_image ? "标题图预览" : "图片预览", "点击图片或返回按钮回到正文");
    int top = UI_CONTENT_TOP;
    if (s_image_origin[0]) {
        char line[sizeof(s_image_origin)]; copy_text(line, sizeof(line), s_image_origin);
        fit_text(line, UI_PX_CAPTION, ui_content_width());
        ui_text(fb, UI_MARGIN, top, UI_PX_CAPTION, line, EPD_DRAW_ALIGN_LEFT, false);
        top += UI_PX_CAPTION + UI_GAP;
    }
    EpdRect area = {UI_MARGIN, top, ui_content_width(), UI_CONTENT_BOTTOM - top};
    if (s_image_pixels && s_image_width && s_image_height) {
        int width = s_image_width, height = s_image_height;
        if (width > area.width) { height = height * area.width / width; width = area.width; }
        if (height > area.height) { width = width * area.height / height; height = area.height; }
        if (width < 1) width = 1;
        if (height < 1) height = 1;
        int left = area.x + (area.width - width) / 2, y0 = area.y + (area.height - height) / 2;
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
            size_t src = (size_t)((int64_t)y * s_image_height / height) * s_image_width +
                         (size_t)((int64_t)x * s_image_width / width);
            epd_draw_pixel(left + x, y0 + y, s_image_pixels[src], fb);
        }
    } else ui_text(fb, area.x, area.y + area.height / 2, UI_PX_CAPTION,
                   s_image_error ? s_image_error : "图片不可用", EPD_DRAW_ALIGN_LEFT, false);
    ui_draw_button(fb, ui_bar_rect(0, 1), "返回正文", false);
    ui_draw_menu_handle(fb, false);
}
static void chapter_name(size_t i, char* out, size_t n) {
    if (book_chapter_title(i, out, n) != ESP_OK || !out[0]) snprintf(out, n, "第 %u 节", (unsigned)i + 1);
}
static void toc_row(int i, char* main, size_t mn, char* sub, size_t sn, char* right, size_t rn, void* user) {
    (void)sub; (void)sn; (void)user;
    chapter_name((size_t)i, main, mn);
    if (i == (int)s_chapter) snprintf(right, rn, "在读");
}
static void notes_row(int i, char* main, size_t mn, char* sub, size_t sn, char* right, size_t rn, void* user);
static void bookmark_row(int i, char* main, size_t mn, char* sub, size_t sn, char* right, size_t rn, void* user) {
    (void)user;
    const aj_bookmark_t* b = ajie_bookmarks_at(i);
    if (!b) return;
    chapter_name(b->chapter, main, mn);
    snprintf(sub, sn, "%s", b->snippet[0] ? b->snippet : "（本页没有文字）");
    snprintf(right, rn, "%u%%", (unsigned)b->pct);
}
// AJie 风格的目录 / 书签列表。/ AJie-style contents and bookmark list.
static void draw_list(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    bool marks = s_view == BOOKMARKS, notes = s_view == NOTES;
    aj_rx_list_t list = {
        .title = s_book_title[0] ? s_book_title : s_title, .bookmarks = marks,
        .bookmark_count = ajie_bookmarks_count(), .notes = notes, .note_count = ajie_hl_count(), .book_font = notes,
        .count = notes ? ajie_hl_count() : marks ? ajie_bookmarks_count() : (int)book_chapter_count(),
        .leaf = ctx->leaf, .current = notes ? s_note_confirm : marks ? -1 : (int)s_chapter,
        .empty = notes ? "还没有书摘：正文里长按选词，点「划线」" : marks ? "还没有书签，在工具栏点「加书签」" : "这本书没有目录",
    };
    aj_rx_draw_list(fb, &list, notes ? notes_row : marks ? bookmark_row : toc_row, NULL);
    if (s_message[0]) aj_rx_draw_toast(fb, s_message);
    else if (s_toast[0]) aj_rx_draw_toast(fb, s_toast);
    ui_draw_menu_handle(fb, false);
}
static void render(app_ctx_t* ctx, uint8_t* fb) {
    sync_handle();
    lock_draw();
    if (s_view == READING && s_comic) {
        aj_cm_draw(fb);
        if (s_comic_menu) aj_cm_draw_menu(fb, s_book_title);
        if (s_toast[0]) aj_rx_draw_toast(fb, s_toast);
        draw_lock_mark(fb);
        unlock_draw();
        return;
    }
    if (s_image_open) { draw_image(fb); unlock_draw(); return; }
    if (s_view == SEARCH) { draw_search(fb); unlock_draw(); return; }
    if (s_view == FIND && s_text) { draw_find(ctx, fb); unlock_draw(); return; }
    if (s_view == INPUT && s_text && s_selb) {
        ui_clear_page(fb);
        aj_rm_draw_input(fb, s_input_mode, s_input_mode == AJ_RM_IN_NOTE ? s_selb->text : NULL, s_selb->input,
                         s_input_mode == AJ_RM_IN_FIND ? AJ_FIND_QUERY + 1 : sizeof(s_selb->input));
        ui_draw_menu_handle(fb, false);
        unlock_draw();
        return;
    }
    if (IS_LIST(s_view) && s_text) { draw_list(ctx, fb); unlock_draw(); return; }
    if (s_view == READING && s_text) {
        draw_reader(fb, s_page, true);
    } else {
        ui_clear_page(fb);
        ui_draw_header(fb, s_view == TOC ? "目录 Contents" : "图书 Books", s_view == TOC ? s_title : s_storage);
        if (s_view != TOC) {
            draw_control(fb, ui_row_rect(0, 3, 176, 72), s_filter == 0 ? "全部来源" : s_filter == 1 ? "TF 卡" : "内置", 110);
            draw_control(fb, ui_row_rect(1, 3, 176, 72), s_recent_sort ? "按最近" : "按名称", 111);
            draw_control(fb, ui_row_rect(2, 3, 176, 72), s_query[0] ? "搜索中" : "搜索", 112);
            char shelf_hint[128];
            snprintf(shelf_hint, sizeof(shelf_hint), "已选 %u 本 · 筛选/重扫清勾选", (unsigned)selected_count());
            ui_text(fb, UI_MARGIN, 264, UI_PX_CAPTION, s_view == BULK && s_batch_message[0] ? s_batch_message : s_message[0] ? s_message : s_view == BULK ? shelf_hint : s_shelf_warning, EPD_DRAW_ALIGN_LEFT, false);
            if (s_view != BULK) ui_text(fb, UI_MARGIN, UI_CONTENT_BOTTOM - UI_PX_CAPTION, UI_PX_CAPTION,
                    s_save_failed ? "进度未保存：点此重试" : "点击打开 · 长按查看详情和管理", EPD_DRAW_ALIGN_LEFT, false);
        }
        if (s_message[0] && s_view == TOC) ui_text(fb, UI_MARGIN, UI_CONTENT_TOP, UI_PX_CAPTION, s_message, EPD_DRAW_ALIGN_LEFT, false);
        if (s_view != TOC && !s_visible_count && s_count)
            ui_text(fb, UI_MARGIN, 308, UI_PX_CAPTION, "当前筛选没有图书", EPD_DRAW_ALIGN_LEFT, false);
        if (!s_message[0] || (s_view != TOC && s_visible_count)) {
            int rows = s_view == TOC ? BOOK_TOC_ROWS : BOOK_ROWS;
            int count = s_view == TOC ? (int)book_chapter_count() : s_visible_count;
            for (int row = 0; row < rows; ++row) {
                int i = ctx->leaf * rows + row;
                if (i >= count) break;
                EpdRect r = row_rect(row, s_view == TOC);
                char name[128], mark[32] = "";
                if (s_view == TOC) {
                    if (book_chapter_title(i, name, sizeof(name)) != ESP_OK) snprintf(name, sizeof(name), "第 %d 节", i + 1);
                } else {
                    copy_text(name, sizeof(name), s_shelf[i].name);
                    if (s_shelf[i].has_progress) snprintf(mark, sizeof(mark), "%s %u%%", s_shelf[i].is_flash ? "内置" : "", s_shelf[i].pct);
                    else if (s_shelf[i].is_flash) copy_text(mark, sizeof(mark), "内置");
                }
                if (s_view == BULK) snprintf(mark, sizeof(mark), "%s", s_shelf[i].selected ? "已选" : "未选");
                if (s_view != TOC && s_shelf[i].removed) snprintf(mark, sizeof(mark), "%s待清理", s_view == BULK && s_shelf[i].selected ? "已选·" : "已删·");
                fit_text(name, UI_PX_BTN, r.width - 2 * UI_PAD - ttf_text_width_px(UI_PX_CAPTION, mark) - UI_GAP);
                if (s_pressed_control == row) ui_draw_pressed_round_rect(fb, r, UI_BTN_RADIUS);
                ui_draw_round_rect(fb, r, UI_BTN_RADIUS, UI_GRAY_BLACK);
                if (s_view == TOC && i == (int)s_chapter) ui_draw_selected_round_rect(fb, r, UI_BTN_RADIUS);
                ui_text_vc(fb, r.x + UI_PAD, r.y + r.height / 2, UI_PX_BTN, name, EPD_DRAW_ALIGN_LEFT, false);
                ui_text_vc(fb, r.x + r.width - UI_PAD, r.y + r.height / 2, UI_PX_CAPTION, mark, EPD_DRAW_ALIGN_RIGHT, false);
            }
        }
        draw_control(fb, ui_bar_rect(0, 3), "上一页", 100);
        draw_control(fb, ui_bar_rect(1, 3), s_view == TOC ? "返回阅读" : s_view == BULK ? "返回书架" : "管理", 101);
        draw_control(fb, ui_bar_rect(2, 3), "下一页", 102);
        if (s_view == BULK) {
            const char* labels[] = {"本页全选", "清除勾选", "重新扫描", "删除所选", "清进度"};
            for (int i = 0; i < 5; ++i) draw_control(fb, batch_rect(i), labels[i], 610 + i);
            draw_batch_confirmation(fb);
        }
        ui_draw_menu_handle(fb, false);
        if (s_view == MANAGE) draw_manage(fb);
        if (s_resume_path[0]) {
            EpdRect panel = {UI_MARGIN - 12, 380, ui_content_width() + 24, 350};
            ui_fill_round_rect(fb, panel, UI_BTN_RADIUS, UI_GRAY_WHITE);
            ui_draw_round_rect(fb, panel, UI_BTN_RADIUS, UI_GRAY_BLACK);
            ui_text(fb, UI_MARGIN, 410, UI_PX_BODY, "继续上次阅读？", EPD_DRAW_ALIGN_LEFT, false);
            char name[256];
            copy_text(name, sizeof(name), s_resume_name);
            fit_text(name, UI_PX_CAPTION, ui_content_width());
            ui_text(fb, UI_MARGIN, 478, UI_PX_CAPTION, name, EPD_DRAW_ALIGN_LEFT, false);
            ui_text(fb, UI_MARGIN, 530, UI_PX_CAPTION, "确认后才加载图书", EPD_DRAW_ALIGN_LEFT, false);
            draw_control(fb, ui_row_rect(0, 2, 620, UI_BTN_H), "留在书架", 700);
            draw_control(fb, ui_row_rect(1, 2, 620, UI_BTN_H), "继续阅读", 701);
        }
    }
    unlock_draw();
}
/* ---- AJie 阅读刷新与仿真翻页 / AJie reader refresh and page curl ----
 * 原则（使用反馈“换一页模糊一下闪一下”，对照 KOReader / Kindle）：每页只变一次。上一版的 Kindle 式是“二值 DU 出页 +
 * 停手 400 ms 补 GL16”，屏上先锯齿再变灰阶，像闪了一下；还有残影：GL16 的出发帧取翻页前 back_fb 的快照，连续快翻时
 * A→B→C 只记得 B，A 的字在 A→B 的 8 帧 DU 里没擦干净、B→C 又没再动、最后 GL16 也认为“白→白不用动”，于是 A 的字留在
 * 白底上。现在按阅读刷新方式一步到位（见 aj_rx_refresh_t）：
 *   清晰文字：正文帧按阈值二值化（预渲染线程里做好），完整 DU（20 相、按真实起点全程驱动）一次刷上；
 *     屏上就是 fb，back_fb 与屏一致，没有补灰阶这一步。有插图的页走 GL16。
 *   灰阶平滑：一次 GL16（全像素，白底也补一帧白推），等于 KOReader 的 partial。
 *   每页全刷：GC16。极速：二值 + 8 帧跟随 DU。
 *   每 N 页（默认 6，同 KOReader/Kindle）与换章（可关）GC16 闪一次清残影。
 * 仿真翻页：旧页（翻页前的屏，s_old_fb）卷起，新页的二值版逐帧露出；每帧只把变化的列用跟随 DU（约 60 ms）推上去。
 * 跟随 DU 欠驱动，所以落定一步按方式收尾：清晰文字把动过的列的 back_fb 写成目标的反色（二值目标的“出发点”取反色
 * 总是对的：屏上与目标不同的像素正好在反色那端，相同的只是多推一遍、看不出变化），再完整 DU——落定这一步肉眼几乎
 * 看不到变化，但把欠驱动的像素推到底；灰阶平滑落定是一次 GL16（灰阶出现，唯一一次可见变化）；每页全刷 GC16。
 * 连续快速翻页（上次落定后 650 ms 内）自动跳过动画，保证跟手。
 * rd4：默认改为灰阶平滑 + 仿真翻页·快（两个关键帧后直接落定）；反推不再限于清晰文字的卷页列，改按“欠驱动账”
 * （见 follow_settle）对所有整屏完整推生效，GL16 落定和收起工具栏也一样。
 * rd4: smooth gray plus the fast curl (two keyframes, then the landing) are the defaults; the far start is no longer
 * limited to crisp-text curl columns but follows the under-drive ledger (see follow_settle) for every whole-screen
 * complete push, GL16 landings and toolbar closes included.
 * Principle (user feedback "each turn blurs, then flashes"; compared with KOReader / Kindle): the page changes once.
 * The previous Kindle style was "binary DU, then a GL16 400 ms after input rests": jagged first, then grays, like a
 * flash. It also ghosted: GL16 started from a snapshot of back_fb taken before the turn, so in rapid turns A->B->C only
 * B was remembered; A's text, under-driven by the 8-frame A->B DU and untouched by B->C, was "white to white" for the
 * final GL16 and stayed on the white background. Now each mode lands in one step (see aj_rx_refresh_t):
 *   crisp text: the body frame is thresholded to binary (done on the preparation task) and one complete DU (20 phases,
 *     driven all the way from the real start) puts it up; the panel equals fb and back_fb, with no gray pass after.
 *     Pages with illustrations use GL16.
 *   smooth gray: one GL16 (full-pixel, the white background gets one push too), i.e. KOReader's partial.
 *   flash every page: GC16. fast: binary plus the 8-frame follow DU.
 *   Every N pages (6 by default, as KOReader/Kindle) and on chapter changes (optional) a GC16 clears ghosting.
 * Page curl: the old page (the panel before the turn, s_old_fb) curls up while the binary new page shows frame by
 * frame; each frame pushes only the changed columns with the follow DU (~60 ms). The follow DU under-drives, so a
 * landing step finishes per mode: crisp text rewrites back_fb over the touched columns to the inverse of the target
 * (for a binary target the inverse is always the right start: pixels that differ sit at that end, equal ones just get
 * pushed again invisibly) and runs a complete DU - nearly invisible, yet every under-driven pixel is driven home;
 * smooth gray lands with one GL16 (grays appear, the only visible change); flash every page lands with GC16.
 * Rapid turns (within 650 ms of the last landing) skip the animation so turning stays responsive. */
#define BOOK_DRAG_START_PX 24        // 横向拖过这么多才开始跟手 / Horizontal travel before following starts
#define BOOK_DRAG_STEP_Q 35          // 跟手时进度至少变这么多（千分）才画下一帧 / Minimum progress change per drag frame (per mille)
#define BOOK_DRAG_COMMIT_Q 200       // 抬手时卷过这么多就翻页 / Release past this progress turns the page
#define BOOK_DRAG_FLICK_MS 300       // 这么快的同向甩动直接翻页 / A same-direction flick this quick commits
#define BOOK_CURL_FRAMES 8           // 标准速度：点按自动播放帧数（含落定）/ Standard: auto-play frames for a tap (landing included)
#define BOOK_CURL_REST_FRAMES 4      // 标准速度：拖动抬手后补完的帧数 / Standard: frames to finish after a drag release
#define BOOK_SLIDE_FRAMES 4          // 滑动标准速度：点按帧数（含落定）/ Slide standard speed: frames for a tap (landing included)
#define BOOK_SLIDE_REST_FRAMES 3     // 滑动标准速度：拖动抬手后补完的帧数 / Slide standard: frames to finish after a drag release
#define BOOK_SLIDE_STEP_Q 70         // 滑动跟手每帧至少变这么多（整屏推一帧约 80 ms）/ Slide drag: minimum change per frame (a whole-screen push takes ~80 ms)
#define BOOK_CURL_RAPID_MS 650       // 距上次落定这么近就跳过动画 / Skip the animation this soon after the last landing
/* rd4 快速档（默认）：真机每帧跟随 DU 推屏 66–86 ms、完整 DU 落定约 269 ms、GL16 约 430 ms，推屏时长与面积无关（帧周期
 * 锁定），所以省时间只能少推几帧。点按：卷起 30%、65% 两个关键帧（跟随 DU），然后直接落定——落定那一步就是“最后一帧”，
 * 新页一次推到位，不再有单独的过程末帧。预计 2×~76 + ~269 ≈ 420–450 ms（清晰文字）。落定是 GL16/GC16（约 430 ms）
 * 时只留 50% 一个关键帧（约 0.52 s），否则会拖到 0.6 s。拖动抬手：剩余 > 40% 时补一个 55% 处的关键帧再落定。
 * rd4 fast speed (default): on the device a follow-DU frame pushes in 66-86 ms, the complete-DU landing takes ~269 ms
 * and GL16 ~430 ms, and push time does not depend on area (locked frame period), so the only saving is fewer frames.
 * Tap: two keyframes at 30% and 65% curled (follow DU), then the landing - the landing is the last frame, pushing the
 * new page home in one go with no separate final animation frame. Expected 2x~76 + ~269 = 420-450 ms (crisp text).
 * When the landing is GL16/GC16 (~430 ms) only one 50% keyframe stays (~0.52 s) instead of dragging to 0.6 s. Drag
 * release: one keyframe 55% of the way when more than 40% is left, then the landing. */
static const int k_curl_keys_fast[] = {300, 650};
static const int k_curl_keys_slow_land[] = {500};
// 滑动快速档：整屏每帧都变，所以只推一个 45% 的关键帧（约 80 ms）就落定；落定慢时 55%。
// Slide fast: every frame changes the whole screen, so one 45% keyframe (~80 ms) and then the landing; 55% when the landing is slow.
static const int k_slide_keys_fast[] = {450};
static const int k_slide_keys_slow_land[] = {550};
// 换页擦除类（百叶窗/中心展开/逐行擦除/淡入淡出/上下推）：整屏每帧都变，只推一个中间关键帧就落定（总时长约 0.5 s）。
// Wipe styles: every frame changes the whole screen, so one middle keyframe and then the landing (about 0.5 s in total).
static const int k_wipe_keys[] = {500};
#define BOOK_BIN_THRESHOLD 10        // 二值化阈值：灰阶 < 10 记黑（主机预览对比过 8 与 10，10 的笔画更接近抗锯齿观感）
                                     // Threshold: gray < 10 is black (host preview compared 8 and 10; 10 matches the
                                     // antialiased stroke weight better)
typedef struct {
    bool armed, active;     // 按下待判 / 正在跟手 / Pressed and deciding / following
    int dir;                // 页方向 +1 下一页，-1 上一页 / Page direction +1 next, -1 previous
    int x0, y0;             // 按下点 / Press origin
    int64_t t0_us;
    unsigned frames;
} drag_t;
static drag_t s_drag;
static aj_curl_t s_curl;                 // 正在进行的卷页 / The curl in progress
static bool s_curl_on;
static EpdRect s_area2;                  // 第二块要推的区域（高度 0 = 没有）/ A second area to push (height 0 = none)
static int s_wipe = -1;                  // 这次动画是擦除类时的样式序号（aj_wipe_t），否则 -1 / Wipe style (an aj_wipe_t) when this animation is a wipe, else -1
static bool s_slide;                     // 这次动画是滑动（否则卷页）/ This animation is the slide (else the curl)
static const uint8_t* s_curl_newp;       // 卷页用的二值新页（拖动开始时备好）/ Binary new page for the curl (ready at drag start)
static int s_curl_lo, s_curl_hi;         // 卷页动过的逻辑列 / Logical columns the curl touched
static uint8_t* s_old_fb;                // 翻页前屏上的帧（PSRAM）/ The frame on the panel before the turn (PSRAM)
static bool s_old_valid;
static uint8_t* s_anim_bin;              // 新页不是二值帧时的二值副本（PSRAM）/ Binary copy when the new page is not binary
static bool s_turn_pending;              // 下次呈现是翻页（动画 + 落定）/ The next present is a turn (animation + landing)
static bool s_turn_anim;                 // 这次翻页可以播动画 / This turn may animate
static int s_turn_vdir;                  // 卷页的视觉方向 / Visual curl direction
static bool s_chapter_turn;              // 这次翻页换了章 / This turn changed chapter
static int s_flash_count;                // 上次整屏闪刷后翻过的页 / Turns since the last flashing refresh
static int64_t s_turn_t0_us;             // 本次翻页开始（输入处理时）/ When this turn started (input handled)
static int64_t s_land_us;                // 上次落定完成 / When the last landing finished
static const EpdWaveform* s_area_wave;   // 局部刷新用的波形，NULL 为默认表 / Waveform for area updates, NULL is the default
static bool s_no_settle;                 // 这次 DU 不排“停手补 GL16”/ This DU schedules no idle GL16 settle
static const char* s_present_label;      // 呈现后打 "reader time" 的标签 / Label for the "reader time" log after presenting

// 只支持倒置竖屏：逻辑列 [x0,x1) 正好是原生行 [H-x1,H-x0)，整行连续内存。
// Inverted portrait only: logical columns [x0,x1) are native rows [H-x1,H-x0), contiguous memory.
static bool curl_supported(app_ctx_t* ctx) {
    return ctx->hl && ctx->hl->front_fb == ctx->fb && epd_get_rotation() == EPD_ROT_INVERTED_PORTRAIT &&
           epd_height() == UI_LOCK_WIDTH && epd_width() == UI_LOCK_HEIGHT && !rotated();
}
static EpdRect cols_rect(int x0, int x1) {
    if (x0 < 0) x0 = 0;
    if (x1 > UI_LOCK_WIDTH) x1 = UI_LOCK_WIDTH;
    return (EpdRect){x0, 0, x1 > x0 ? x1 - x0 : 0, UI_LOCK_HEIGHT};
}
static const EpdRect k_all = {0, 0, UI_LOCK_WIDTH, UI_LOCK_HEIGHT};
// 整帧二值化（一次处理 8 个像素）：灰阶 n < 10 → 0，否则 15。n >= 10 ⇔ bit3 且 (bit2 或 bit1)。
// Binarize a whole frame, 8 pixels per word: gray n < 10 → 0, else 15. n >= 10 ⇔ bit3 and (bit2 or bit1).
_Static_assert(BOOK_BIN_THRESHOLD == 10, "frame_binarize hard-codes the threshold 10");
static void frame_binarize(uint8_t* dst, const uint8_t* src) {
    const size_t words = fb_bytes() / 4;
    const uint32_t* s = (const uint32_t*)src;
    uint32_t* d = (uint32_t*)dst;
    for (size_t i = 0; i < words; ++i) {
        const uint32_t w = s[i];
        const uint32_t white = (w >> 3) & ((w >> 2) | (w >> 1)) & 0x11111111u;
        d[i] = white * 0xFu;
    }
}
// 屏上这一页是纯黑白帧（清晰文字/极速且没有插图）。/ The page on the panel is a binary frame (crisp text or fast, no illustrations).
static bool page_binary(void) { return aj_rx_refresh_binary() && !s_cur_gray; }
static const char* refresh_label(void) {
    static const char* const k[AJ_RX_RF_COUNT] = {"text", "gray", "flash", "fast", "quick"};
    const aj_rx_refresh_t m = aj_rx_refresh();
    return m < AJ_RX_RF_COUNT ? k[m] : "?";
}
/* ---- rd4 欠驱动账：跟随 DU 推过的像素，屏上实际状态 ≠ back_fb / rd4 under-drive ledger ----
 * 主机上用波形表推演（components/e0470_epaper_waveform，rd4/wfdump）：0→15 完整 DU 推白 18 相、跟随 DU 只有 8 相；
 * 15→0 完整 DU 18 相、跟随 7 相；GL16 15→15 只补 1 相白推，DU 15→15 一相不推。所以跟随 DU 之后 back_fb 说“白”、
 * 屏上其实是浅灰的像素（旧字被卷页背面/阴影盖过、工具栏格子按下又抬起、加载提示擦掉的旧内容），在下一次“白→白”
 * 时不会被驱动——这就是落定后、关工具栏后留下的残影。
 * 办法：凡是推过跟随 DU，就记一笔；下一次整屏的完整推（DU / GL16）之前，把 back_fb 里“目标是纯白”的像素改成黑、
 * “目标是纯黑”的改成白（中间灰保持原样，GL16 对灰目标本身就先压黑再回灰，能自我校正），于是每个纯黑白像素都按
 * 满程推一遍：DU 18 相、GL16 推白 18 相 / 压黑 13 相。已在目标端的像素只是被“多推”，肉眼看不出变化（0.10.0 的
 * 清晰文字卷页落定已经这样做过，真机确认看不出）。GC16 整屏刷后清账。代价：被反推的白底多一次单向推动（直流不平衡），
 * 只在推过跟随 DU 之后发生，和厂商 GC16 的 15→15（11 黑 17 白）同量级。
 * Host replay of the tables (components/e0470_epaper_waveform, rd4/wfdump): 0->15 is 18 white phases in the complete
 * DU but 8 in the follow DU; 15->0 is 18 vs 7; GL16 15->15 adds a single white push and DU 15->15 none. So after a
 * follow DU, pixels that back_fb calls white but that are really light gray (old text under the curl's back or
 * shadow, a toolbar tile pressed and released, old content wiped by the loading hint) are not driven on the next
 * "white to white" - the ghost left after landings and after closing the toolbar. Fix: record every follow-DU push;
 * before the next whole-screen complete push (DU / GL16) rewrite back_fb so pure-white targets read black and pure-
 * black targets read white (mid grays stay; GL16 drives gray targets through black anyway and corrects itself), so
 * every black/white pixel gets the full travel: DU 18 phases, GL16 18 white / 13 black. Pixels already there are
 * merely pushed again, which is invisible (0.10.0's crisp curl landing did exactly this, confirmed on the device). A
 * full GC16 clears the ledger. Cost: one extra one-way push on the white background (DC imbalance), only after follow
 * DU pushes, the same order as the vendor GC16's 15->15 (11 black, 17 white). */
static bool s_follow_dirty;
static void follow_mark(void) { s_follow_dirty = true; }
// 整个缓冲：纯白目标 → back 黑，纯黑目标 → back 白，灰保持。一次 8 像素。调用方随后必须推整屏（k_all）。
// Whole buffer: pure-white targets make back black, pure-black make it white, grays stay; 8 pixels per word. The
// caller must push the whole screen (k_all) right after.
static void back_force_far(app_ctx_t* ctx) {
    const size_t words = fb_bytes() / 4;
    const uint32_t* f = (const uint32_t*)ctx->hl->front_fb;
    uint32_t* b = (uint32_t*)ctx->hl->back_fb;
    const uint32_t flip = display_invert() ? 0xFFFFFFFFu : 0u;  // 夜间模式：back 是屏上极性，目标取反 / night mode: back is the panel polarity, so the target is inverted
    for (size_t i = 0; i < words; ++i) {
        const uint32_t w = f[i] ^ flip;
        const uint32_t ones = w & (w >> 1) & (w >> 2) & (w >> 3) & 0x11111111u;      // nibble == 15
        const uint32_t zeros = ~(w | (w >> 1) | (w >> 2) | (w >> 3)) & 0x11111111u;  // nibble == 0
        const uint32_t m15 = ones * 0xFu, m0 = zeros * 0xFu;
        b[i] = (b[i] & ~(m15 | m0)) | m0;
    }
}
// 有欠驱动账就反推并清账；返回是否做了（做了就必须推整屏）。fast=true 表示接下来仍是跟随 DU，账不清。
// When the ledger is open, force the far start and settle it; returns whether it did (then push the whole screen).
// still_follow=true means the coming push is itself a follow DU, so the ledger stays open.
static bool follow_settle(app_ctx_t* ctx, bool still_follow) {
    if (!s_follow_dirty || !ctx->hl) return false;
    back_force_far(ctx);
    if (!still_follow) s_follow_dirty = false;
    return true;
}
// 落定：ctx->fb 已是真页。animated 时 [x0,x1) 是动画动过的列。/ Landing: ctx->fb holds the true page. When animated,
// [x0,x1) are the columns the animation touched.
// rd4：反推不再只限“动画动过的列”，而是看欠驱动账（工具栏、加载提示、页脚跟随 DU 也算），反推后一律推整屏
// （推屏时长与面积无关）。GL16 落定以前在卷页后直接从 back_fb 出发，卷页背面盖过的旧字是“白→白”只补 1 相，
// 留下残影——现在同样先反推。
// rd4: the far start no longer covers only the columns the animation touched; it follows the under-drive ledger
// (toolbar, loading hint and footer follow DUs count too) and then pushes the whole screen (push time does not depend
// on area). A GL16 landing used to start straight from back_fb after a curl, so old text covered by the curl's back
// was "white to white" with a single push and ghosted; it now forces the far start too.
static enum EpdDrawError land(app_ctx_t* ctx, int x0, int x1, bool animated) {
    const int64_t t0 = esp_timer_get_time();
    enum EpdDrawError err;
    const char* how;
    const aj_rx_refresh_t m = aj_rx_refresh();
    if (s_full || m == AJ_RX_RF_FLASH) {
        how = "gc16";
        err = update_display_full(ctx->hl);
        s_follow_dirty = false;
    } else if (!page_binary()) {
        // 定期整理残影用 GL16 整屏（不黑闪），只有“每页全刷”模式才用 GC16。/ Periodic ghost cleaning uses a whole-screen GL16 (no black flash); only the every-page-flash mode uses GC16.
        how = follow_settle(ctx, false) ? "gl16-far" : "gl16";
        err = update_display_area_with(ctx->hl, &E0470_WAVEFORM, MODE_GL16, k_all);
    } else if (m == AJ_RX_RF_FAST) {
        // 极速：落定本身还是跟随 DU，反推只让残留多挨 8 相，账不清（整屏刷新最多 4 页一次）。
        // Fast: the landing is itself a follow DU; the far start only gives leftovers 8 more phases, the ledger stays.
        const bool far = follow_settle(ctx, true);
        how = far ? "follow-du-far" : "follow-du";
        err = update_display_area_with(ctx->hl, &E0470_FOLLOW_WAVEFORM, MODE_DU,
                                       animated && !far ? cols_rect(x0, x1) : k_all);
    } else {
        how = follow_settle(ctx, false) ? "du-far" : "du";
        err = update_display_area_with(ctx->hl, &E0470_WAVEFORM, MODE_DU, k_all);
    }
    s_land_us = esp_timer_get_time();
    ESP_LOGI(TAG, "reader time land mode=%s %s cols=%d %lld ms", refresh_label(), how, animated ? x1 - x0 : UI_LOCK_WIDTH,
             (long long)((s_land_us - t0) / 1000));
    return err;
}
// 新页的二值帧：本来就是二值就直接用预备好的帧，否则二值化一份。/ The binary new page: the prepared frame when it
// is already binary, else a binarized copy.
static const uint8_t* curl_new_page(void) {
    if (aj_rx_refresh_binary() && !s_next_gray) return s_next_fb;
    if (!s_anim_bin) s_anim_bin = heap_caps_aligned_alloc(16, fb_bytes(), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_anim_bin) return NULL;
    frame_binarize(s_anim_bin, s_next_fb);
    return s_anim_bin;
}
static void curl_drop(void) {
    if (s_curl_on) aj_curl_end(&s_curl);
    s_curl_on = false;
    s_curl_newp = NULL;
    s_drag = (drag_t){0};
}
static bool curl_begin(int vdir, bool peel_bottom) {
    if (s_curl_on) return true;
    if (!aj_curl_begin(&s_curl, vdir, peel_bottom)) return false;
    s_curl_on = true;
    s_slide = aj_rx_anim() == AJ_RX_ANIM_SLIDE;
    s_wipe = aj_rx_anim() == AJ_RX_ANIM_WIPE ? aj_rx_wipe_kind() : -1;
    s_curl_lo = UI_LOCK_WIDTH; s_curl_hi = 0;
    return true;
}
// 按当前样式合成一帧（滑动或卷页）。/ Compose one frame in the current style (slide or curl).
static void anim_compose(app_ctx_t* ctx, const uint8_t* newp, int q, int* x0, int* x1) {
    if (s_wipe >= 0) aj_wipe_frame(&s_curl, (aj_wipe_t)s_wipe, q, ctx->fb, s_old_fb, newp, x0, x1);
    else if (s_slide) aj_slide_frame(&s_curl, q, ctx->fb, s_old_fb, newp, x0, x1);
    else aj_curl_frame(&s_curl, q, ctx->fb, s_old_fb, newp, x0, x1);
}
// 合成并推一帧。/ Compose and push one frame.
static void curl_push(app_ctx_t* ctx, const uint8_t* newp, int q) {
    const int64_t t0 = esp_timer_get_time();
    int x0, x1;
    anim_compose(ctx, newp, q, &x0, &x1);
    const int64_t t1 = esp_timer_get_time();
    if (x1 > x0) {
        follow_mark();
        guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_FOLLOW_WAVEFORM, MODE_DU, cols_rect(x0, x1)));
        if (x0 < s_curl_lo) s_curl_lo = x0;
        if (x1 > s_curl_hi) s_curl_hi = x1;
    }
    ESP_LOGI(TAG, "reader time curl frame q=%d cols=%d draw=%lld push=%lld ms", q, x1 - x0, (long long)((t1 - t0) / 1000),
             (long long)((esp_timer_get_time() - t1) / 1000));
}
// 末帧只合成不推：取得要落定的列范围。/ Compose the final frame without pushing: it yields the columns to land.
static void curl_finish(app_ctx_t* ctx, const uint8_t* newp, int target);
// 从当前进度播到 target（帧数 n，缓动），末帧不推（交给落定）。/ Play from the current progress to target in n eased
// frames; the final one is not pushed (the landing does it).
static void curl_play(app_ctx_t* ctx, const uint8_t* newp, int target, int n) {
    const int q0 = s_curl.q;
    for (int i = 1; i < n; ++i) {
        const int q = q0 + (target - q0) * aj_curl_ease(i, n) / AJ_CURL_ONE;
        if (q != s_curl.q) curl_push(ctx, newp, q);
    }
    curl_finish(ctx, newp, target);
}
// 快速档：只推给定的关键帧（keys 是从当前进度到 target 的路程千分比），帧间不等待，末帧交给落定。
// Fast speed: push only the given keyframes (keys are per mille of the way from the current progress to target), with
// no wait between frames; the final frame goes to the landing.
static void curl_play_keys(app_ctx_t* ctx, const uint8_t* newp, int target, const int* keys, int nk) {
    const int q0 = s_curl.q;
    for (int i = 0; i < nk; ++i) {
        const int q = q0 + (target - q0) * keys[i] / AJ_CURL_ONE;
        if (q != s_curl.q && q != target) curl_push(ctx, newp, q);
    }
    curl_finish(ctx, newp, target);
}
static void curl_finish(app_ctx_t* ctx, const uint8_t* newp, int target) {
    // 末帧只合成不推：取得要落定的列范围。/ The final frame is composed, not pushed: it yields the columns to land.
    int x0, x1;
    anim_compose(ctx, newp, target, &x0, &x1);
    if (x1 > x0) {
        if (x0 < s_curl_lo) s_curl_lo = x0;
        if (x1 > s_curl_hi) s_curl_hi = x1;
    }
}
/* ---- 水波纹翻页 / Ripple page turn ----
 * 用户要的是“字迹本身在变”：新页文字从触点向外一圈圈扩散，波前是半程的灰（糊），波过之后变成清晰的纯黑白，
 * 把“先模糊再清晰”的过程完整展示出来。用连续 DU：每次扫描只发一个 DU 相位，差异像素按到触点的距离错开起始、各自连续驱动
 * RIPPLE_PHASES 个相位，所以同一时刻屏上同时有“还没动的旧字、正在变的糊字、已经清晰的新字”三个带。
 * 波前扩散到最远角共 RIPPLE_STEPS 次扫描。不画任何纸张/阴影，不滑动。
 * The user wants the glyphs themselves to change: the new page's text spreads outward from the touch point, the wavefront
 * is half-way gray (blurry) and behind it the text settles to crisp black/white, showing the blur-to-sharp transition in
 * full. Continuous DU: each scan emits one DU phase; differing pixels start staggered by their distance to the touch and
 * are each driven RIPPLE_PHASES consecutive phases, so the screen holds three bands at once: untouched old text, blurry
 * changing text, crisp new text. RIPPLE_STEPS scans carry the front to the farthest corner. No paper, no shading, no slide. */
#define RIPPLE_STEPS 8
#define RIPPLE_PHASES 5
#define RIPPLE_ORIGIN_MS 900  // 触点这么近之内的翻页用触点做圆心，否则（按键、电源键）用屏幕中心 / Within this of a touch the touch is the centre, else (keys) the screen centre
static int s_ripple_ox, s_ripple_oy;
static int64_t s_ripple_o_ms = -100000;
// 返回 true：波纹已把新页画到屏上（back_fb 已同步），调用方再按刷新方式收尾。
// True: the ripple has put the new page on the panel (back_fb synced); the caller finishes per the refresh mode.
static bool ripple_play(app_ctx_t* ctx, const uint8_t* newp) {
    if (!ctx->continuous_ready || !ctx->hl || !ctx->hl->back_fb || !s_old_fb || !newp) return false;
    int lx = UI_LOCK_WIDTH / 2, ly = UI_LOCK_HEIGHT / 2;
    if (ctx->now_ms - s_ripple_o_ms >= 0 && ctx->now_ms - s_ripple_o_ms < RIPPLE_ORIGIN_MS) { lx = s_ripple_ox; ly = s_ripple_oy; }
    int px, py;
    continuous_du_from_logical(lx, ly, &px, &py);
    enum EpdDrawError rerr = EPD_DRAW_SUCCESS;
    const int64_t t0 = esp_timer_get_time();
    const int scans = continuous_du_ripple(ctx->hl, newp, s_old_fb, px, py, RIPPLE_STEPS, RIPPLE_PHASES, &rerr);
    ESP_LOGI(TAG, "reader time ripple origin=(%d,%d) scans=%d err=%d %lld ms", lx, ly, scans, (int)rerr,
             (long long)((esp_timer_get_time() - t0) / 1000));
    if (scans <= 0) return false;
    follow_mark();  // 连续 DU 是欠驱动：下一次整屏完整推之前反推 / Continuous DU under-drives: far start before the next whole push
    guard_draw_result(ctx->hl, rerr);
    // 屏上现在是二值新页：front 放真页（可能是灰阶），back 记屏上实际样子。/ The panel now shows the binary new page: front holds
    // the true page (maybe gray), back records what is really up there.
    memcpy(ctx->hl->back_fb, newp, fb_bytes());
    return true;
}
// 翻页呈现：确保下一页缓冲是这一页的真帧，按需播动画，再落定。/ Turn present: make sure the next-page buffer holds this
// page's true frame, animate if allowed, then land.
static enum EpdDrawError turn_present(app_ctx_t* ctx) {
    const int64_t t0 = esp_timer_get_time();
    const size_t n = fb_bytes();
    ensure_prep();
    if (s_next_fb) {
        lock_draw();
        if (s_next_page != (int)s_page) { memcpy(s_next_fb, ctx->fb, n); s_next_page = (int)s_page; s_next_gray = s_cur_gray; }
        unlock_draw();
    }
    // 连续快翻：从“输入处理时”量到上次落定结束（以前用呈现开始时刻，多算了取页/画页的时间）。
    // Rapid turns: measured from input handling to the end of the last landing (it used the present start before,
    // which added the page fetch/paint time).
    const int64_t gap_us = s_land_us ? s_turn_t0_us - s_land_us : INT64_MAX;
    const bool rapid = !s_curl_on && gap_us < BOOK_CURL_RAPID_MS * 1000LL;
    bool anim = s_turn_anim && s_next_fb && s_old_valid && aj_rx_anim() != AJ_RX_ANIM_OFF && !display_invert() && curl_supported(ctx) &&
                !s_chapter_turn && !rapid;
    const uint8_t* newp = anim ? curl_new_page() : NULL;
    // 水波纹：不用卷页缓冲，直接从旧页帧到新页帧。成功后新页已在屏上，按刷新方式收尾。
    // Ripple: no curl buffers, straight from the old page frame to the new one. After success the new page is on the panel.
    if (anim && aj_rx_anim() == AJ_RX_ANIM_RIPPLE) {
        anim = false;
        if (ripple_play(ctx, newp)) {
            const int64_t t1 = esp_timer_get_time();
            memcpy(ctx->fb, s_next_fb, n);
            enum EpdDrawError rerr2 = EPD_DRAW_SUCCESS;
            if (aj_rx_refresh_quick() && page_binary() && !s_full) {
                // 先快后精：波纹本身已是黑白清晰页，不再落定；停手后细化（带反推）。
                // Quick-then-refine: the ripple already left a crisp binary page; no landing, the rest refines (with far start).
                s_land_us = esp_timer_get_time();
            } else {
                rerr2 = land(ctx, 0, UI_LOCK_WIDTH, false);
            }
            ESP_LOGI(TAG, "reader time turn ripple mode=%s turn=%lld anim=%lld land=%lld visible=%lld ms", refresh_label(),
                     (long long)((t0 - s_turn_t0_us) / 1000), (long long)((t1 - t0) / 1000),
                     (long long)((s_land_us - t1) / 1000), (long long)((s_land_us - s_turn_t0_us) / 1000));
            curl_drop();
            s_old_valid = false;
            s_ripple_o_ms = -100000;
            return rerr2;
        }
        // 波纹不可用（差异像素太多等）：不带动画直接落定。/ Ripple unavailable (too many pixels...): land without animation.
    }
    if (anim && (!newp || !curl_begin(s_turn_vdir, true))) anim = false;
    enum EpdDrawError err;
    if (anim) {
        const bool dragged = s_curl.q > 0;
        if (!aj_rx_anim_fast()) {
            curl_play(ctx, newp, AJ_CURL_ONE, s_slide ? (dragged ? BOOK_SLIDE_REST_FRAMES : BOOK_SLIDE_FRAMES)
                                                      : (dragged ? BOOK_CURL_REST_FRAMES : BOOK_CURL_FRAMES));
        }
        else if (dragged) {
            static const int rest[] = {550};
            curl_play_keys(ctx, newp, AJ_CURL_ONE, rest, AJ_CURL_ONE - s_curl.q > 400 ? 1 : 0);
        } else {
            // 落定慢（GL16/GC16）时少推一帧。/ One keyframe fewer when the landing is slow (GL16/GC16).
            const bool slow = s_full || aj_rx_refresh() == AJ_RX_RF_FLASH || !page_binary();
            if (s_wipe >= 0) curl_play_keys(ctx, newp, AJ_CURL_ONE, k_wipe_keys, 1);
            else if (s_slide) curl_play_keys(ctx, newp, AJ_CURL_ONE, slow ? k_slide_keys_slow_land : k_slide_keys_fast, 1);
            else if (slow) curl_play_keys(ctx, newp, AJ_CURL_ONE, k_curl_keys_slow_land, 1);
            else curl_play_keys(ctx, newp, AJ_CURL_ONE, k_curl_keys_fast, 2);
        }
        const int64_t t1 = esp_timer_get_time();
        memcpy(ctx->fb, s_next_fb, n);
        err = land(ctx, s_curl_lo, s_curl_hi, true);
        ESP_LOGI(TAG, "reader time turn %s speed=%s dragged=%d turn=%lld anim=%lld land=%lld visible=%lld ms",
                 s_slide ? "slide" : "curl", aj_rx_anim_fast() ? "fast" : "std", dragged,
                 (long long)((t0 - s_turn_t0_us) / 1000), (long long)((t1 - t0) / 1000),
                 (long long)((s_land_us - t1) / 1000), (long long)((s_land_us - s_turn_t0_us) / 1000));
    } else {
        // 没有动画时 ctx->fb 就是真页（paint_reading 已画好）。/ Without animation ctx->fb is already the true page.
        if (s_curl_on) memcpy(ctx->fb, s_next_fb, n);
        // 推屏要约 0.47 s，主核在这期间只是在等；next 帧缓冲此刻已空闲，先让预渲染线程在另一核上画“下一页”，
        // 推完时它多半已经画好，翻页后不再原地等 ~180 ms（以前是推完才启动再等它）。预渲染要切 epdiy 旋转时不能与推屏并行。
        // The push takes ~0.47 s and the main core only waits; the next-frame buffer is free now, so let the preparation
        // task draw the next page on the other core meanwhile. It is usually done when the push ends, so the turn no longer
        // waits ~180 ms in place (it used to start after the push and then wait). Not with an epdiy rotation switch.
#if AJIE_PREP_EARLY
        if (!s_curl_on && !prep_rotates()) s_prep_early = kick_prep();
#endif
        err = land(ctx, 0, UI_LOCK_WIDTH, false);
        ESP_LOGI(TAG, "reader time turn mode=%s rapid=%d gap=%lld turn=%lld land=%lld visible=%lld ms", refresh_label(),
                 rapid, (long long)(gap_us == INT64_MAX ? -1 : gap_us / 1000),
                 (long long)((t0 - s_turn_t0_us) / 1000), (long long)((s_land_us - t0) / 1000),
                 (long long)((s_land_us - s_turn_t0_us) / 1000));
    }
    curl_drop();
    s_old_valid = false;
    return err;
}
// 翻页前留住屏上的帧，仿真翻页要从它卷起。/ Keep the frame on the panel before a turn; the curl starts from it.
static void snapshot_old(app_ctx_t* ctx) {
    s_old_valid = false;
    if (aj_rx_anim() == AJ_RX_ANIM_OFF || !curl_supported(ctx) || s_view != READING || s_image_open) return;
    if (!s_old_fb) s_old_fb = heap_caps_aligned_alloc(16, fb_bytes(), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_old_fb) { log_heap("curl no memory"); return; }
    memcpy(s_old_fb, ctx->fb, fb_bytes());
    s_old_valid = true;
}
// 释放动画缓冲（离页、内存紧张）。/ Free the animation buffers (leaving, low memory).
static void curl_free(void) {
    curl_drop();
    free(s_old_fb); s_old_fb = NULL;
    free(s_anim_bin); s_anim_bin = NULL;
    s_old_valid = false;
}
/* ---- 跟手卷页 / Finger-following curl ----
 * 横向拖动：卷角跟着手指（按下点在下半屏卷下角，上半屏卷上角），进度 = 拖过的距离 / 可拖距离；
 * 每变 3.5% 画一帧（一帧约 60 ms，约 15 fps）。抬手卷过 20% 或快速甩动就补完翻页，否则卷回去。
 * Sideways drag: the corner follows the finger (a press in the lower half peels the bottom corner, the upper half the
 * top), progress = distance dragged / distance available; a frame per 3.5% change (~60 ms each, ~15 fps). Releasing
 * past 20% or flicking finishes the turn, otherwise the page curls back. */
static int drag_progress(int x) {
    const int w = UI_LOCK_WIDTH;
    int d, span;
    if (s_slide) {  // 滑动：内容跟着手指 1:1，拖满一个屏宽翻完 / Slide: the content follows the finger 1:1, a full screen width finishes the turn
        d = s_drag.dir > 0 ? s_drag.x0 - x : x - s_drag.x0;
        const int qs = d * AJ_CURL_ONE / w;
        return qs < 0 ? 0 : qs > AJ_CURL_ONE ? AJ_CURL_ONE : qs;
    }
    if (s_drag.dir > 0) { span = s_drag.x0 > w / 3 ? s_drag.x0 : w / 3; d = s_drag.x0 - x; }
    else { span = w - s_drag.x0 > w / 3 ? w - s_drag.x0 : w / 3; d = x - s_drag.x0; }
    int q = d * AJ_CURL_ONE / span;
    return q < 0 ? 0 : q > AJ_CURL_ONE ? AJ_CURL_ONE : q;
}
static bool drag_arm(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    s_drag.armed = false;
    if (aj_rx_anim() == AJ_RX_ANIM_OFF || aj_rx_anim() == AJ_RX_ANIM_RIPPLE || aj_rx_anim() == AJ_RX_ANIM_WIPE || s_view != READING || !s_text || s_image_open || s_toolbar || s_sheet ||
        s_end_card || s_clear_confirm || s_resume_path[0] || s_swallow || !curl_supported(ctx) ||
        book_layout_vertical() || s_touch_lock || s_curl_on) return false;
    s_drag = (drag_t){.armed = true, .x0 = ev->x0, .y0 = ev->y0};
    return true;
}
// 开始跟手：确认有目标页、把它画进下一页帧缓冲（预渲染好就直接用），留一份旧页。
// Start following: make sure the target page exists, have it in the next-page buffer (reuse a prepared frame), keep the old page.
static bool drag_start(app_ctx_t* ctx, int dir) {
    const int64_t t0 = esp_timer_get_time();
    if (dir > 0 && s_page + 1 >= book_layout_page_count() && !book_layout_complete()) {
        lock_draw();
        invalidate_prep();
        bool ok = book_layout_extend(2);
        unlock_draw();
        if (!ok) return false;
    }
    // 跨章（要载入新章节）不跟手，抬手时按普通滑动翻页。/ No following across chapters; the release turns normally.
    if (dir > 0 ? s_page + 1 >= book_layout_page_count() : s_page == 0) return false;
    ensure_prep();
    if (!s_next_fb) return false;
    snapshot_old(ctx);
    if (!s_old_valid) return false;
    const int target = (int)s_page + dir;
    const bool cached = s_next_page == target;
    if (!cached) {
        lock_draw();
        s_prep_page = -1;
        draw_reader(s_next_fb, (size_t)target, false);
        s_next_page = target;
        s_next_gray = s_draw_gray;
        unlock_draw();
    }
    s_curl_newp = curl_new_page();
    if (!s_curl_newp || !curl_begin(dir, s_drag.y0 >= UI_LOCK_HEIGHT / 2)) { curl_drop(); s_old_valid = false; return false; }
    s_drag.active = true;
    s_drag.dir = dir;
    s_drag.t0_us = t0;
    s_drag.frames = 0;
    ESP_LOGI(TAG, "reader time drag start dir=%d cached=%d %lld ms", dir, cached, (long long)((esp_timer_get_time() - t0) / 1000));
    return true;
}
// 手指按着时每轮调用；返回 true 表示这一轮归跟手处理。/ Called each tick while touching; true means following owns the tick.
static bool drag_track(app_ctx_t* ctx) {
    if (!s_drag.armed || !ctx->touch || !ctx->touch->touched) return false;
    const int x = ctx->touch->x, y = ctx->touch->y;
    const int ax = abs(x - s_drag.x0), ay = abs(y - s_drag.y0);
    if (!s_drag.active) {
        if (ay >= BOOK_DRAG_START_PX && ay >= ax) { s_drag.armed = false; return false; }  // 竖向：不是翻页 / Vertical: not a turn
        if (ax < BOOK_DRAG_START_PX || ax <= ay) return true;
        if (!drag_start(ctx, x < s_drag.x0 ? 1 : -1)) { s_drag.armed = false; return false; }
    }
    const int q = drag_progress(x);
    if (abs(q - s_curl.q) >= (s_slide ? BOOK_SLIDE_STEP_Q : BOOK_DRAG_STEP_Q) || ((q == 0 || q == AJ_CURL_ONE) && q != s_curl.q)) {
        if (s_curl_newp) { curl_push(ctx, s_curl_newp, q > AJ_CURL_ONE - 1 ? AJ_CURL_ONE - 1 : q); ++s_drag.frames; }
    }
    return true;
}
// 取消：卷回去，旧页按方式落定。/ Cancel: curl back and land the old page per mode.
static void drag_revert(app_ctx_t* ctx) {
    const int64_t t0 = esp_timer_get_time();
    const int dir = s_drag.dir;
    if (s_curl_newp && s_curl.q > 0) {
        if (!aj_rx_anim_fast()) curl_play(ctx, s_curl_newp, 0, 3);
        else {
            static const int back[] = {450};
            curl_play_keys(ctx, s_curl_newp, 0, back, s_curl.q > 350 ? 1 : 0);
        }
    }
    memcpy(ctx->fb, s_old_fb, fb_bytes());
    if (s_curl_hi > s_curl_lo) guard_draw_result(ctx->hl, land(ctx, s_curl_lo, s_curl_hi, true));
    ESP_LOGI(TAG, "reader time drag cancel frames=%u cols=%d %lld ms", s_drag.frames, s_curl_hi - s_curl_lo,
             (long long)((esp_timer_get_time() - t0) / 1000));
    curl_drop();
    s_old_valid = false;
    // 上一页方向借用了下一页缓冲，重新预备下一页。/ The previous-page drag borrowed the next-page buffer; prepare the next page again.
    if (dir < 0 && kick_prep()) xSemaphoreTake(s_prep_done, portMAX_DELAY);
}
static app_redraw_t turn_page_by(app_ctx_t* ctx, int dir, bool user);
// 抬手：过阈值或快速甩动就翻页（呈现时补完并落定），否则取消。/ Release: past the threshold or a flick turns (finished
// and landed in present), else cancel.
static app_redraw_t drag_release(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    const int q = drag_progress(ev->x);
    const bool flick = (s_drag.dir > 0 ? ev->type == UI_GESTURE_SWIPE_L : ev->type == UI_GESTURE_SWIPE_R) &&
                       ev->hold_ms <= BOOK_DRAG_FLICK_MS;
    if (q < BOOK_DRAG_COMMIT_Q && !flick) { drag_revert(ctx); return APP_REDRAW_DONE; }
    s_drag.active = false;
    app_redraw_t r = turn_page_by(ctx, s_drag.dir, true);
    if (r != APP_REDRAW_AREA) {
        // 没翻成（读完卡片等）：放下动画，整屏重画。/ The turn did not happen (end card etc.): drop the curl, repaint.
        curl_drop();
        s_old_valid = false;
        return r == APP_REDRAW_NONE ? APP_REDRAW_FULL : r;
    }
    return r;
}
// 工具栏、设置面板等盖在正文上的东西出现/收起：整页重画，只推变化像素。出现用 8 帧跟随 DU（约 100 ms），收起按
// 阅读刷新方式落定（二值页完整 DU，灰阶页 GL16），收起时被盖过的像素都会变化，因此都被完整驱动一遍。
// An overlay (toolbar, settings sheet) appears or goes away: repaint the page and push changed pixels only. Appearing
// uses the 8-frame follow DU (~100 ms); going away lands per mode (complete DU on binary pages, GL16 on gray ones),
// and every pixel the overlay covered changes then, so each gets fully driven.
static app_redraw_t overlay_paint(app_ctx_t* ctx, bool appearing, const char* label) {
    lock_draw();
    draw_reader(ctx->fb, s_page, true);
    s_cur_gray = s_draw_gray;
    unlock_draw();
    sync_handle();
    s_area = k_all;
    s_area2.height = 0;
    s_reader_split = false;
    s_no_settle = true;
    s_present_label = label;
    if (appearing) {
        // 工具栏出现改用普通 DU（跟随 DU 欠驱动，工具栏会发淡）。/ Plain DU for the toolbar appearing: follow DU under-drives and the toolbar looks pale.
        s_area_wave = NULL; s_mode = MODE_DU;
        // 灰阶页（默认的灰阶平滑）：DU 只有黑白两态，整屏跟随 DU 会把抗锯齿的灰字边量化成白，正文整页变淡。工具栏只盖上下两条，
        // 所以只推这两条，正文一像素都不动；二值页本来就是纯黑白，整屏照旧。
        // Gray pages (the default smooth gray): DU only has black and white, so a whole-screen follow DU quantizes the
        // anti-aliased gray edges of the text to white and the body turns pale. The toolbar covers only the top and
        // bottom bands, so push just those and leave the body untouched; binary pages are pure black and white and keep
        // the whole-screen push.
        if (s_toolbar && (!page_binary() || s_refined)) {
            EpdRect top, bottom;
            aj_rx_toolbar_bands(&top, &bottom);
            s_area = top;
            s_area2 = bottom;
        }
    }
    else if (page_binary()) { s_area_wave = NULL; s_mode = MODE_DU; }
    else { s_area_wave = NULL; s_mode = MODE_GL16; }
    return APP_REDRAW_AREA;
}
static bool present(app_ctx_t* ctx, app_redraw_t redraw) {
    if (redraw == APP_REDRAW_NONE || redraw == APP_REDRAW_DONE) {
        s_area_wave = NULL; s_no_settle = false; s_present_label = NULL;
        return true;
    }
    // 阅读器自己管整屏 GC16 的节奏（“整屏刷新”设置），关掉系统攒次数自动升 GC16。
    // The reader paces its own GC16 flashes ("full refresh" setting); turn off the loop's auto-promotion.
    if (s_view == READING && s_text) display_set_auto_promote(false);
    const bool turn = redraw == APP_REDRAW_AREA && s_turn_pending && s_view == READING && s_text && ctx->hl;
    s_turn_pending = false;
    if (!turn && s_curl_on && !s_drag.active) { curl_drop(); s_old_valid = false; }
    // 按下时预先留的旧页（见 on_touch）只在紧接着的翻页里有效，别的呈现改了屏就作废。
    // The old page kept at touch-down (see on_touch) is valid only for the turn right after; any other present voids it.
    else if (!turn && !s_drag.active) s_old_valid = false;
    int64_t start = esp_timer_get_time();
    // 进页（CLEAN）也要先画：此前它直接 GL16 推旧 fb。/ Entering (CLEAN) must render too; it used to push the stale fb.
    if (redraw == APP_REDRAW_PAGE || redraw == APP_REDRAW_FULL || redraw == APP_REDRAW_CLEAN) {
        render(ctx, ctx->fb);
        if (s_view == READING && s_text && !s_image_open) s_cur_gray = s_draw_gray;
    }
    enum EpdDrawError err;
    bool prep;
    int64_t drawn;
    // 开书首帧：按刷新方式一步出页（清晰文字/极速完整 DU 约 230 ms，不再整屏 GL16/GC16）。
    // First paint after opening: one step per mode (complete DU ~230 ms for crisp text/fast, no whole GL16/GC16).
    const bool first = s_open_t0_us && s_view == READING && s_text && !s_image_open && ctx->hl &&
                       (redraw == APP_REDRAW_PAGE || redraw == APP_REDRAW_FULL || redraw == APP_REDRAW_CLEAN);
    if (turn) {
        drawn = esp_timer_get_time();
        err = turn_present(ctx);
        // 新页上屏后再预备下一页（预渲染要用这块缓冲）；无动画的翻页已在推屏前启动过。
        // Prepare the next page only after this one is up (it reuses the buffer); a turn without animation already started it before the push.
        prep = s_prep_early ? true : kick_prep();
        s_prep_early = false;
    } else if (first) {
        prep = kick_prep();
        if (prep && prep_rotates()) { xSemaphoreTake(s_prep_done, portMAX_DELAY); prep = false; }
        drawn = esp_timer_get_time();
        if (redraw == APP_REDRAW_CLEAN || aj_rx_refresh() == AJ_RX_RF_FLASH) {
            err = update_display_full(ctx->hl);
            s_follow_dirty = false;
        } else {
            // 开书前的“加载中”提示是跟随 DU，擦掉的旧内容可能欠驱动：先反推。/ The loading hint was a follow DU and
            // the content it wiped may be under-driven: force the far start first.
            follow_settle(ctx, false);
            err = update_display_area_with(ctx->hl, &E0470_WAVEFORM, page_binary() ? MODE_DU : MODE_GL16, k_all);
        }
        s_land_us = esp_timer_get_time();
    } else {
        prep = kick_prep();
        // 预渲染会切 epdiy 旋转时不能与刷屏并行（刷屏按当前旋转换算区域）。/ When preparation switches the epdiy
        // rotation it must not overlap the update (areas are converted with the current rotation).
        if (prep && prep_rotates()) { xSemaphoreTake(s_prep_done, portMAX_DELAY); prep = false; }
        drawn = esp_timer_get_time();
        if (redraw == APP_REDRAW_FULL || redraw == APP_REDRAW_CLEAN || s_full) {
            err = update_display_full(ctx->hl);
            s_follow_dirty = false;
        } else if (redraw == APP_REDRAW_AREA) {
            const bool reading = s_view == READING && s_text && !s_image_open;
            if (s_area_wave == &E0470_FOLLOW_WAVEFORM) follow_mark();
            // 收起工具栏/设置面板等整屏完整推：先按欠驱动账反推，盖过的地方和按过的格子都推到底。
            // Closing the toolbar or sheet (a whole-screen complete push): force the far start per the ledger, so
            // covered areas and pressed tiles are driven home.
            else if (reading && !s_area_wave && rect_eq(s_area, k_all) && (s_mode == MODE_DU || s_mode == MODE_GL16)) {
                if (follow_settle(ctx, false)) ESP_LOGI(TAG, "reader time settle far %s", s_present_label ? s_present_label : "area");
            }
            err = update_display_area_with(ctx->hl, s_area_wave ? s_area_wave : &E0470_WAVEFORM, s_mode, s_area);
            if (s_area2.height) {
                err = (enum EpdDrawError)(err | update_display_area_with(ctx->hl, s_area_wave ? s_area_wave : &E0470_WAVEFORM,
                                                                         s_mode, s_area2));
            }
            if (s_reader_split) {
                follow_mark();
                // 页码即时更新；百分比不变时轨道像素不变，DU不会擦掉整条轨道。
                // Page numbers stay current; unchanged percentages leave the track unchanged, so DU never wipes the whole track.
                err = (enum EpdDrawError)(err | update_display_area_with(ctx->hl, &E0470_FOLLOW_WAVEFORM,
                                                                         MODE_DU, progress_rect()));
                ESP_LOGI(TAG, "reader regions body_h=%d footer=diff pct=%u", s_area.height, percent(s_page));
            }
        }
        else err = update_display_mode(ctx->hl, APP_PAGE_REFRESH_MODE);
    }
    int64_t displayed = esp_timer_get_time();
    if (prep) xSemaphoreTake(s_prep_done, portMAX_DELAY);
    // 二值页上的 DU 已是最终画面，不排“停手补 GL16”。/ A DU on a binary page is final; no idle GL16 settle.
    const bool final_du = s_no_settle || (s_view == READING && s_text && page_binary()) || s_area_wave;
    if (redraw == APP_REDRAW_AREA && s_mode == MODE_DU && !s_full && !turn && !final_du) {
        s_du_area = s_du_count ? ui_rect_union(s_du_area, s_area) : s_area;
        ++s_du_count;
        s_du_ms = esp_timer_get_time() / 1000;
    } else s_du_count = 0;
    ESP_LOGI(TAG, "present draw=%lld display=%lld join=%lld ms", (drawn - start) / 1000,
             (displayed - drawn) / 1000, (esp_timer_get_time() - displayed) / 1000);
    if (s_present_label) {
        ESP_LOGI(TAG, "reader time %s mode=%s push=%lld ms", s_present_label, refresh_label(), (long long)((displayed - drawn) / 1000));
    }
    if (s_open_t0_us) {
        ESP_LOGI(TAG, "reader time open to first paint %lld ms (first push %lld ms, mode=%s)",
                 (long long)((esp_timer_get_time() - s_open_t0_us) / 1000), (long long)((displayed - drawn) / 1000), refresh_label());
        s_open_t0_us = 0;
    }
    guard_draw_result(ctx->hl, err);
    // 先快后精：整屏黑白 DU 落定（翻页、开书、收起工具栏等）后排一次灰阶细化；只推局部（页脚时钟、工具栏条）不排。
    // Quick-then-refine: after a whole-screen binary DU landing (turn, open, closing the toolbar...) queue one gray
    // refinement; partial pushes (footer clock, toolbar bands) do not.
    if (aj_rx_refresh_quick() && s_view == READING && s_text && !s_image_open && page_binary() && !s_full &&
        (turn || first || (redraw != APP_REDRAW_NONE && !s_area_wave && s_mode == MODE_DU && rect_eq(s_area, k_all)) ||
         redraw == APP_REDRAW_PAGE || redraw == APP_REDRAW_FULL || redraw == APP_REDRAW_CLEAN)) {
        s_refine_armed = true;
        s_refined = false;
        s_refine_ms = esp_timer_get_time() / 1000;
    } else if (s_full || !aj_rx_refresh_quick()) {
        s_refine_armed = false;
        s_refined = false;
    }
    s_full = false;
    s_reader_split = false;
    s_mode = MODE_GL16;
    s_area_wave = NULL;
    s_no_settle = false;
    s_present_label = NULL;
    s_area2.height = 0;
    return true;
}
static app_redraw_t paint_reading(app_ctx_t* ctx, enum EpdDrawMode mode) {
    int64_t started = esp_timer_get_time();
    lock_draw();
    bool cached = !s_toolbar && !s_clear_confirm && !s_sheet && !s_end_card && !s_toast[0] && !overlay_live() &&
                  s_next_fb && s_next_page == (int)s_page;
    if (cached) {
        memcpy(ctx->fb, s_next_fb, fb_bytes());
        s_clock_min = clock_minute();
        s_cur_gray = s_next_gray;
    } else { draw_reader(ctx->fb, s_page, true); s_cur_gray = s_draw_gray; }
    unlock_draw();
    sync_handle();
    ESP_LOGI(TAG, "paint cached=%d ms=%lld", cached, (esp_timer_get_time() - started) / 1000);
    s_area = reader_area();
    s_reader_split = aj_rx_footer_on() && !rotated();
    s_mode = mode;
    return APP_REDRAW_AREA;
}
static void loading_detail(app_ctx_t* ctx, const char* text, const char* detail) {
    lock_draw();
    EpdRect r = {UI_MARGIN, UI_BAR_TOP + 8, ui_bar_rect(0, 1).width, 80};
    ui_clear_rect_fast(ctx->fb, r);
    ui_text(ctx->fb, r.x, r.y, UI_PX_CAPTION, text, EPD_DRAW_ALIGN_LEFT, false);
    if (detail) ui_text(ctx->fb, r.x, r.y + 36, UI_PX_CAPTION, detail, EPD_DRAW_ALIGN_LEFT, false);
    unlock_draw();
    follow_mark();
    // 8 帧跟随 DU（约为 20 帧完整 DU 的三分之一时间），提示一闪而过不拖慢开书。
    // 8-frame follow DU (about a third of the 20-frame full DU), so the hint does not slow opening.
    guard_draw_result(ctx->hl, update_display_area_with(ctx->hl, &E0470_FOLLOW_WAVEFORM, MODE_DU, r));
}
static void loading(app_ctx_t* ctx, const char* text) { loading_detail(ctx, text, NULL); }
static app_redraw_t open_image(app_ctx_t* ctx, size_t block_index) {
    if (block_index >= s_block_count || !s_blocks[block_index].image_src) return APP_REDRAW_NONE;
    blk_t* block = &s_blocks[block_index];
    img_slot_t* cached = img_find(block_index);
    if (cached && cached->px && (s_image_block != block_index || !s_image_pixels)) {
        // 正文里已经解好的图直接借来全屏看。/ Borrow an image already decoded for the page.
        free_image();
        s_image_pixels = cached->px; s_image_width = cached->w; s_image_height = cached->h;
        s_image_borrowed = true;
        s_image_block = block_index;
    }
    if (s_image_block != block_index || !s_image_pixels) {
        free_image();
        invalidate_prep();
        loading_detail(ctx, "正在加载图片…", "加载后可返回原阅读位置");
        lock_draw();
        free(s_next_fb); s_next_fb = NULL;
        esp_err_t err = book_chapter_load_image(s_chapter, block->image_src, &s_image_pixels, &s_image_width, &s_image_height);
        if (err == ESP_ERR_NO_MEM || err == ESP_ERR_NOT_SUPPORTED) {
            // 腾空正文插图缓存再试一次。/ Empty the inline cache and try once more.
            img_cache_clear();
            err = book_chapter_load_image(s_chapter, block->image_src, &s_image_pixels, &s_image_width, &s_image_height);
        }
        unlock_draw();
        ensure_prep();
        s_image_block = block_index;
        if (err != ESP_OK) {
            s_image_error = err == ESP_ERR_NO_MEM ? "内存不足，请返回后重试" :
                            err == ESP_ERR_NOT_FOUND ? "图片文件缺失" :
                            err == ESP_ERR_INVALID_SIZE ? "图片超出大小限制或文件损坏" : "图片损坏或格式暂不支持";
        }
        if (block->image_repeated && !block->image_title) {
            char title[160] = {0};
            (void)book_chapter_title(block->image_first_chapter, title, sizeof(title));
            snprintf(s_image_origin, sizeof(s_image_origin), "已读最早：第 %u 节 · %s", (unsigned)block->image_first_chapter + 1, title);
        }
    }
    s_image_open = true;
    s_size_settle_ms = 0;
    invalidate_prep();
    return APP_REDRAW_PAGE;
}

static const char* book_error_message(esp_err_t err) {
    if (err == ESP_ERR_NO_MEM) return "解析失败：内存不足，请稍后重试";
    if (err == ESP_ERR_INVALID_RESPONSE) return "文件不完整或已损坏，请重新下载后再传";
    if (err == ESP_ERR_INVALID_SIZE) return "书里有超大章节或资源，暂时打不开";
    if (err == ESP_ERR_NOT_ALLOWED) return "该书有 DRM，无法打开";
    if (err == ESP_ERR_NOT_SUPPORTED) return "文件格式、压缩或加密暂不支持";
    if (err == ESP_ERR_NOT_FOUND) return "书籍或章节缺失，请检查文件和卡";
    return "解析失败：文件异常，请重新传入";
}

/* ---- 文件与进度 / Files and progress ---- */
static void free_book(void) {
    // KOReader：合书时上传进度（没开同步时立即返回）。/ KOReader: push progress on close (returns at once when sync is off).
    if (s_path[0] && s_text && book_layout_page_count()) ajie_kosync_book_closed(s_path, (int)percent(s_page), (int)s_chapter);
    // 离开这本书：结束统计会话、卸下书签、停自动翻页。所有关书路径（回书架、换书、离页、锁屏下电、卡失效）都经过这里。
    // Leaving the book: end the stats session, unload bookmarks, stop auto turning. Every close path
    // (shelf, next book, page exit, power-down lock, media loss) goes through here.
    if (s_text && book_layout_page_count()) s_stats_pct = (int)percent(s_page);
    if (s_comic) s_stats_pct = aj_cm_pct();
    if (s_stats_open) {
        s_stats_open = false;
        ajie_stats_book_close(esp_timer_get_time() / 1000, s_stats_pct);
    }
    ajie_bookmarks_unload();
    ajie_hl_unload();
    ajie_find_free();
    sel_close();
    s_flash_ch = -1;
    s_note_confirm = -1;
    curl_drop();
    s_old_valid = s_turn_pending = false;
    s_auto_step = 0;
    s_sheet = s_end_card = s_tz_edit = false;
    s_toast[0] = 0;
    pending_progress_t* pending = pending_find(s_path);
    if (pending && !pending->dirty) pending_discard(s_path);
    // A5：预渲染线程可能正在画下一页（读正文、排版和插图），释放必须在绘制锁里。
    // A5: the preparation task may be drawing the next page (reading text, layout and images); free under the lock.
    lock_draw();
    invalidate_prep();
    free_image();
    img_cache_clear();
    book_layout_free();
    free(s_text);
    html_blocks_free(s_blocks, s_block_count);
    fn_free();
    s_blocks = NULL;
    s_block_count = 0;
    s_text = NULL;
    s_text_len = 0;
    book_close();
    if (s_comic) aj_cm_close();
    s_comic = s_comic_menu = false;
    unlock_draw();
    s_path[0] = 0;
    s_plan_line[0] = 0;
    log_heap("closed");
}
// 内存不足时先放掉能重建的缓存：插图、下一页帧、字形缓存、书库封面。
// On out-of-memory release rebuildable caches first: images, the next-page frame, glyph cache, library covers.
static void release_caches(void) {
    lock_draw();
    invalidate_prep();
    free_image();
    img_cache_clear();
    free(s_next_fb); s_next_fb = NULL;
    curl_free();
    s_turn_pending = false;
    ttf_font_cache_clear();
    unlock_draw();
    ajie_library_release_cache();
    log_heap("released");
}
// 丢掉当前章节正文（书源仍开着），给新章节腾地方。/ Drop the current chapter text (the source stays open) to make room.
static void drop_chapter(void) {
    lock_draw();
    invalidate_prep();
    book_layout_free();
    free(s_text); s_text = NULL; s_text_len = 0;
    html_blocks_free(s_blocks, s_block_count); s_blocks = NULL; s_block_count = 0;
    fn_free();
    unlock_draw();
}
static bool s_quiet_load;               // 开书时已经提示过，换章不再重复刷提示 / Opening already showed a hint
static bool load_chapter(app_ctx_t* ctx, size_t chapter, size_t offset, bool last_page) {
    int64_t t0 = esp_timer_get_time();
    if (!s_quiet_load) loading_detail(ctx, "正在加载和排版…", "长章节需要更多时间，请稍候");
    int64_t t_hint = esp_timer_get_time();
    // 旧章节的插图换章后用不上，先放掉降低峰值。/ The old chapter's images are useless after the switch; free them first.
    lock_draw(); free_image(); img_cache_clear(); unlock_draw();
    log_heap("chapter load");
    html_text_t loaded = {0};
    esp_err_t err = book_chapter_load_blocks(chapter, &loaded);
    int64_t t_parse = esp_timer_get_time();
    // 内存不足：放缓存重试；还不够就连当前章节一起放掉再试，失败后把原章节读回来。
    // Out of memory: release caches and retry; if still short, drop the current chapter too, and reload it on failure.
    if (err == ESP_ERR_NO_MEM) {
        ESP_LOGW(TAG, "chapter %u out of memory, releasing caches", (unsigned)chapter);
        release_caches();
        err = book_chapter_load_blocks(chapter, &loaded);
    }
    bool dropped = false;
    size_t keep_chapter = s_chapter, keep_offset = s_text ? book_layout_page_start_offset(s_page) : 0;
    if (err == ESP_ERR_NO_MEM && s_text && !s_in_restore) {
        ESP_LOGW(TAG, "chapter %u still out of memory, dropping chapter %u", (unsigned)chapter, (unsigned)s_chapter);
        drop_chapter();
        dropped = true;
        log_heap("chapter dropped");
        err = book_chapter_load_blocks(chapter, &loaded);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "chapter load failed: %s", esp_err_to_name(err));
        log_heap("chapter failed");
        char msg[sizeof(s_message)];
        copy_text(msg, sizeof(msg), book_error_message(err));
        if (dropped) {
            s_in_restore = true;
            bool back = load_chapter(ctx, keep_chapter, keep_offset, false);
            s_in_restore = false;
            if (!back) { free_book(); s_view = SHELF; ctx->leaf = 0; }
        }
        copy_text(s_message, sizeof(s_message), msg);
        return false;
    }
    // 简繁转换在显示层：只改内存里的这章，字节长度不变，偏移照旧。/ Conversion is display-only: it changes this chapter
    // in memory with byte lengths kept, so offsets stay valid.
    if (aj_more_zh()) ajie_zhconv_apply(loaded.utf8, loaded.len, (aj_zh_mode_t)aj_more_zh());
    lock_draw();
    invalidate_prep();
    int64_t t_layout = esp_timer_get_time();
    bool ok = book_layout_begin_blocks(loaded.utf8, loaded.len, loaded.blocks, loaded.count, body_rect(), s_px);
    // 先完成续读页；其余页由 tick 分批排版，上一章末页仍须定位到末尾。
    // Finish the resume page first; ticks paginate the rest, while previous-chapter navigation needs its end.
    while (ok && !book_layout_complete() &&
           (last_page || book_layout_page_start_offset(book_layout_page_count()) <= offset))
        ok = book_layout_extend(2);
    if (!ok) {
        html_text_free(&loaded);
        bool restored = s_text && book_layout_build_blocks(s_text, s_text_len, s_blocks, s_block_count, body_rect(), s_px);
        unlock_draw();
        if (!restored) {
            free_book();
            s_view = SHELF;
            ctx->leaf = 0;
        }
        copy_text(s_message, sizeof(s_message), "排版失败：内存不足或章节过长");
        return false;
    }
    free(s_text);
    html_blocks_free(s_blocks, s_block_count);
    free_image();
    fn_free();
    s_text = loaded.utf8;
    s_text_len = loaded.len;
    s_blocks = loaded.blocks;
    s_block_count = loaded.count;
    s_fn_refs = loaded.refs; s_fn_ref_count = loaded.ref_count;
    s_fn_anchors = loaded.anchors; s_fn_anchor_count = loaded.anchor_count;
    s_chapter = chapter;
    s_page = last_page ? book_layout_page_count() - 1 : book_layout_page_for_offset(offset);
    if (book_chapter_title(chapter, s_title, sizeof(s_title)) != ESP_OK)
        snprintf(s_title, sizeof(s_title), "第 %u 节", (unsigned)chapter + 1);
    if (aj_more_zh()) ajie_zhconv_apply(s_title, strlen(s_title), (aj_zh_mode_t)aj_more_zh());
    copy_text(s_font_path, sizeof(s_font_path), ttf_font_path());
    s_layout_rect = body_rect();
    s_message[0] = 0;
    unlock_draw();
    ensure_prep();
    log_heap("chapter ready");
    int64_t t_end = esp_timer_get_time();
    ESP_LOGI(TAG, "reader time chapter %u hint=%lld extract+parse=%lld layout=%lld (pages=%u%s) total=%lld ms blocks=%u bytes=%u",
             (unsigned)chapter, (long long)((t_hint - t0) / 1000), (long long)((t_parse - t_hint) / 1000),
             (long long)((t_end - t_layout) / 1000), (unsigned)book_layout_page_count(), book_layout_complete() ? "" : "+",
             (long long)((t_end - t0) / 1000), (unsigned)s_block_count, (unsigned)s_text_len);
    return true;
}
// 书名：先看 AJie 书库（有 OPF 书名缓存），再读 EPUB 的 OPF，最后用文件名去掉扩展名。
// Title: the AJie library first (cached OPF title), then the EPUB OPF, then the file name without extension.
static void resolve_book_title(const char* path) {
    s_book_title[0] = 0;
    for (int i = 0; i < ajie_library_count(); ++i) {
        const aj_book_t* b = ajie_library_at(i);
        if (b && b->meta_ready && b->title[0] && !strcmp(b->path, path)) { copy_text(s_book_title, sizeof(s_book_title), b->title); return; }
    }
    // 开书时已从 OPF 取到书名，不再为书名重开一次 ZIP。/ The OPF title was captured while opening; no second ZIP pass.
    if (book_title(s_book_title, sizeof(s_book_title)) == ESP_OK && s_book_title[0]) return;
    const char* name = strrchr(path, '/');
    copy_text(s_book_title, sizeof(s_book_title), name ? name + 1 : path);
    char* dot = strrchr(s_book_title, '.');
    if (dot && dot != s_book_title) *dot = 0;
}
// 阅读计划的页脚一句（主任务算，预渲染只读）。/ The footer plan line (computed on the main task, read by preparation).
static void plan_refresh(void) {
    s_plan_line[0] = 0;
    if (!s_path[0]) return;
    int pct = s_comic ? aj_cm_pct() : s_text && book_layout_page_count() ? (int)percent(s_page) : -1;
    if (pct >= 0) aj_plan_line(s_path, pct, s_plan_line, sizeof(s_plan_line));
}
// 打开图片书（CBZ / 图片目录 / 纯图片 PDF）。/ Open a picture book (CBZ, image folder, image-only PDF).
static bool open_comic(app_ctx_t* ctx, const char* path) {
    save_progress();
    free_book();
    s_open_t0_us = esp_timer_get_time();
    loading_detail(ctx, "正在打开图片书…", "PDF 要先读目录，大文件请稍候");
    lock_draw();
    free(s_next_fb); s_next_fb = NULL;
    bool ok = aj_cm_open(path, 0);
    unlock_draw();
    if (!ok) {
        copy_text(s_message, sizeof(s_message), aj_cm_error()[0] ? aj_cm_error() : "这本图片书打不开");
        ensure_prep();
        s_open_t0_us = 0;
        return false;
    }
    copy_text(s_path, sizeof(s_path), path);
    s_file_size = book_comic_size_key();
    s_comic = true;
    book_progress_t p = {0};
    if (book_progress_load(path, s_file_size, &p) && p.chapter > 0 && p.chapter < aj_cm_pages()) {
        lock_draw(); aj_cm_goto(p.chapter); unlock_draw();
    }
    ensure_prep();
    s_view = READING;
    s_toolbar = s_clear_confirm = s_batch_confirm = s_comic_menu = false;
    s_flash_count = s_comic_turns = 0;
    resolve_book_title(path);
    comic_save();
    s_stats_pct = aj_cm_pct();
    ajie_stats_book_open(path, s_book_title, s_stats_pct);
    s_stats_open = true;
    plan_refresh();
    ESP_LOGI(TAG, "comic opened pages=%u page=%u", (unsigned)aj_cm_pages(), (unsigned)aj_cm_page() + 1);
    return true;
}
static bool open_book(app_ctx_t* ctx, const char* path) {
    if (!strncmp(path, "/sdcard/", 8)) {
        read_pico_sd_info_t sd = {0};
        read_pico_sd_get_info(&sd);
        if (!sd.present || !sd.mounted) {
            copy_text(s_message, sizeof(s_message), "TF 卡不可用，请重新挂载后打开");
            return false;
        }
    }
    // 自动续读也不能绕过同路径旧文件的清理重试。
    // Automatic resume must also finish cleanup of the old file at this path.
    if (delete_retry_find(path)) {
        copy_text(s_message, sizeof(s_message), "文件已删除，进度清理失败，请重试");
        return false;
    }
    // 文字型 PDF 走文字阅读器（probe 成功会保持打开，book_open 复用）；扫描版/漫画 PDF 仍走图片阅读。
    // A text PDF goes to the text reader (a successful probe stays open and book_open reuses it); scanned/comic PDFs keep the picture reader.
    if (book_comic_path(path) && !book_pdf_text_probe(path)) return open_comic(ctx, path);
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (uint64_t)st.st_size > UINT32_MAX) {
        copy_text(s_message, sizeof(s_message), "无法读取文件，请检查存储卡");
        return false;
    }
    if (strncmp(path, "/flash/", 7) == 0 && st.st_size > BOOK_STORE_FLASH_FILE_MAX) {
        copy_text(s_message, sizeof(s_message), "内置存储单本限 1 MB");
        return false;
    }
    if (!pending_reserve(path)) {
        copy_text(s_message, sizeof(s_message), "内存不足，无法保留待保存进度");
        return false;
    }
    save_progress();
    free_book();
    if (!pending_reserve(path)) {
        copy_text(s_message, sizeof(s_message), "内存不足，无法打开图书");
        return false;
    }
    s_open_t0_us = esp_timer_get_time();
    loading_detail(ctx, "正在解析图书…", "大书需要更多时间，请稍候");
    ESP_LOGI(TAG, "reader time open hint %lld ms", (long long)((esp_timer_get_time() - s_open_t0_us) / 1000));
    // 持绘制锁释放下一页缓存，降低解析峰值。/ Release the next-page buffer under the drawing lock to reduce parsing peaks.
    lock_draw(); free(s_next_fb); s_next_fb = NULL; unlock_draw();
    int64_t open_started = esp_timer_get_time();
    log_heap("open");
    esp_err_t err = book_open(path);
    if (err == ESP_ERR_NO_MEM) {
        ESP_LOGW(TAG, "open out of memory, releasing caches");
        release_caches();
        err = book_open(path);
    }
    int64_t source_ms = (esp_timer_get_time() - open_started) / 1000;
    ESP_LOGI(TAG, "reader time open source %lld ms", (long long)source_ms);
    if (err == ESP_OK && book_kind() == BOOK_KIND_EPUB) {
        book_epub_timing_t et;
        book_epub_last_timing(&et);
        ESP_LOGI(TAG, "reader time open epub index=%s zip=%d opf=%d nav=%d save=%d ms", et.cached ? "hit" : "miss",
                 et.zip_ms, et.opf_ms, et.nav_ms, et.save_ms);
    }
    ensure_prep();
    if (err != ESP_OK) {
        pending_progress_t* pending = pending_find(path);
        if (pending && !pending->dirty) pending_discard(path);
        copy_text(s_message, sizeof(s_message), book_error_message(err));
        ESP_LOGW(TAG, "open failed: %s", esp_err_to_name(err));
        s_open_t0_us = 0;
        return false;
    }
    copy_text(s_path, sizeof(s_path), path);
    aj_rx_book_bind(path);  // 全局偏好 + 本书独立排版（如果有）/ global prefs plus this book's own typesetting, if any
    s_file_size = (uint32_t)st.st_size;
    book_progress_t p = {0};
    int64_t t_progress = esp_timer_get_time();
    bool resume = pending_restore(path, s_file_size, &p) || book_progress_load(path, s_file_size, &p);
    ESP_LOGI(TAG, "reader time open progress %lld ms", (long long)((esp_timer_get_time() - t_progress) / 1000));
    s_px = resume ? p.px : app_settings_book_px();
    if (s_px < BOOK_PX_MIN || s_px > BOOK_PX_MAX) s_px = 48;
    // 生词释义开着就先装词书（只装一次，约一两秒）。/ With glosses on, load the word books first (once, a second or two).
    const int64_t t_gloss0 = esp_timer_get_time();
    if (aj_more_gloss() && !ajie_gloss_ready()) {
        loading_detail(ctx, "正在载入词书…", "生词释义用背单词的六级/考研等词书");
        lock_draw(); ajie_gloss_load(); unlock_draw();
    }
    apply_style();
    size_t chapter = resume && p.chapter < book_chapter_count() ? p.chapter : 0;
    s_quiet_load = true;
    const int64_t t_load0 = esp_timer_get_time();
    bool loaded = load_chapter(ctx, chapter, resume && p.chapter == chapter ? p.byte_off : 0, false);
    const int64_t t_load1 = esp_timer_get_time();
    s_quiet_load = false;
    if (!loaded) {
        free_book();
        s_open_t0_us = 0;
        return false;
    }
    int64_t t_meta = esp_timer_get_time();
    s_view = READING;
    s_toolbar = s_clear_confirm = s_batch_confirm = false;
    s_unsaved = s_flash_count = 0;
    s_size_settle_ms = 0;
    pending_mark_latest(s_path);
    save_progress();
    int64_t t_saved = esp_timer_get_time();
    resolve_book_title(path);
    int64_t t_title = esp_timer_get_time();
    ajie_bookmarks_load(path, s_file_size);
    ajie_hl_load(path, s_file_size, s_book_title);
    int64_t t_marks = esp_timer_get_time();
    s_stats_pct = (int)percent(s_page);
    ajie_stats_book_open(path, s_book_title, s_stats_pct);
    s_stats_open = true;
    ajie_kosync_book_opened(path, s_stats_pct);
    plan_refresh();
    ESP_LOGI(TAG, "reader time open save=%lld title=%lld bookmarks=%lld stats+sync=%lld ms",
             (long long)((t_saved - t_meta) / 1000), (long long)((t_title - t_saved) / 1000),
             (long long)((t_marks - t_title) / 1000), (long long)((esp_timer_get_time() - t_marks) / 1000));
    // 从书架/首页进来时短暂提示上次读到哪一页。/ A short hint of the page you left off at when coming in from the shelf or home.
    if (resume && (s_page > 0 || s_chapter > 0)) {
        char hint[48];
        snprintf(hint, sizeof(hint), aj_tr("上次读到 第 %u 页"), (unsigned)(s_page + 1));
        set_toast(ctx, hint);
        s_toast_until_ms = ctx->now_ms + 1500;
    }
    // 开书耗时汇总（tools/open_time_report.py 读这一行）：source=解析/建索引，gloss=词书，layout=首章解码+排版+首屏，
    // meta=存进度/标题/书签/统计，total=点书到可以画首页。
    // Open-time summary (read by tools/open_time_report.py): source=parse/index, gloss=word books, layout=first chapter
    // decode+layout+first page, meta=progress/title/bookmarks/stats, total=tap to ready-to-paint.
    ESP_LOGI(TAG, "reader time open summary kind=%d chapters=%u pages=%u source=%lld gloss=%lld layout=%lld meta=%lld total=%lld ms",
             book_kind(), (unsigned)book_chapter_count(), (unsigned)book_layout_page_count(), (long long)source_ms,
             (long long)((t_load0 - t_gloss0) / 1000), (long long)((t_load1 - t_load0) / 1000),
             (long long)((esp_timer_get_time() - t_load1) / 1000), (long long)((esp_timer_get_time() - s_open_t0_us) / 1000));
    ESP_LOGI(TAG, "opened kind=%d chapters=%u pages=%u px=%d source=%lld chapter=%lld ms", book_kind(), (unsigned)book_chapter_count(), (unsigned)book_layout_page_count(), s_px,
             (long long)source_ms, (long long)((esp_timer_get_time() - open_started) / 1000 - source_ms));
    return true;
}
static app_redraw_t resume_choice(app_ctx_t* ctx, bool confirmed) {
    if (!s_resume_path[0]) return APP_REDRAW_NONE;
    char path[BOOK_STORE_PATH_MAX];
    copy_text(path, sizeof(path), s_resume_path);
    s_resume_path[0] = 0;
    if (confirmed) open_book(ctx, path);
    return APP_REDRAW_PAGE;
}
/* ---- 书架数据 / Shelf data ---- */
static bool shelf_matches(const shelf_entry_t* item) {
    return item->search_match && (s_filter == 0 || (s_filter == 1 && !item->is_flash) || (s_filter == 2 && item->is_flash));
}
static int compare_books(const void* a, const void* b) {
    const shelf_entry_t* x = a;
    const shelf_entry_t* y = b;
    if (shelf_matches(x) != shelf_matches(y)) return shelf_matches(x) ? -1 : 1;
    if (s_recent_sort && x->recent != y->recent) return x->recent > y->recent ? -1 : 1;
    int name = strcasecmp(x->name, y->name);
    return name ? name : strcmp(x->path, y->path);
}
static void sort_shelf(app_ctx_t* ctx) {
    if (s_count > 1) qsort(s_shelf, s_count, sizeof(*s_shelf), compare_books);
    s_visible_count = 0;
    while (s_visible_count < s_count && shelf_matches(&s_shelf[s_visible_count])) ++s_visible_count;
    ctx->leaf = 0;
}
static bool shelf_reserve(void) {
    if ((size_t)s_count < s_shelf_capacity) return true;
    if (s_count == INT_MAX) return false;
    size_t cap = s_shelf_capacity ? s_shelf_capacity * 2 : 32;
    if (cap > INT_MAX || cap > SIZE_MAX / sizeof(*s_shelf)) return false;
    shelf_entry_t* entries = heap_caps_realloc(s_shelf, cap * sizeof(*entries), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!entries) return false;
    s_shelf = entries;
    s_shelf_capacity = cap;
    return true;
}

// 在删除文件前预留记录，避免删除成功后才遇到内存不足。
// Reserve before unlink so allocation failure never loses a completed deletion's retry.
static delete_retry_t* delete_retry_reserve(const shelf_entry_t* entry) {
    delete_retry_t* existing = delete_retry_find(entry->path);
    if (existing) return existing;
    delete_retry_t* p = heap_caps_malloc(sizeof(*p), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = malloc(sizeof(*p));
    if (!p) return NULL;
    p->entry = *entry;
    p->next = s_delete_retries;
    s_delete_retries = p;
    return p;
}
static void delete_retry_discard(const char* path) {
    delete_retry_t** p = &s_delete_retries;
    while (*p) {
        if (!strcmp((*p)->entry.path, path)) {
            delete_retry_t* old = *p;
            *p = old->next;
            free(old);
            return;
        }
        p = &(*p)->next;
    }
}
static void scan_shelf(app_ctx_t* ctx) {
    s_count = 0;
    s_visible_count = 0;
    s_message[0] = 0;
    s_shelf_warning[0] = 0;
    if (!book_store_flash_ready()) loading(ctx, "初始化内置存储…");
    book_store_root_t roots[2];
    int n = 0;
    esp_err_t root_err = book_store_roots(roots, &n);
    bool truncated = false, unreadable = root_err != ESP_OK || book_store_roots_degraded(), skipped = false;
    s_storage[0] = 0;
    for (int i = 0; i < n; ++i) {
        char capacity[64];
        snprintf(capacity, sizeof(capacity), "%s%s %.1f MB", i ? " · " : "", roots[i].is_flash ? "内置余" : "TF余", book_store_free_bytes(&roots[i]) / 1048576.0);
        strncat(s_storage, capacity, sizeof(s_storage) - strlen(s_storage) - 1);
        DIR* dir = opendir(roots[i].path);
        if (!dir) { unreadable = true; continue; }
        struct dirent* ent;
        for (;;) {
            errno = 0;
            ent = readdir(dir);
            if (!ent) { if (errno) unreadable = true; break; }
            const char* ext = strrchr(ent->d_name, '.');
            // AJie：图片书 .cbz/.pdf 与含图片的子目录也上架。/ AJie: picture books (.cbz/.pdf, image folders) too.
            const bool dir_entry = ent->d_type == DT_DIR && ent->d_name[0] != '.';
            if (!dir_entry && (!ext || !book_format_listable(book_format_of(ent->d_name)))) continue;
            shelf_entry_t candidate = {0};
            shelf_entry_t* item = &candidate;
            int len = snprintf(item->path, sizeof(item->path), "%s/%s", roots[i].path, ent->d_name);
            if (len < 0 || (size_t)len >= sizeof(item->path) || strlen(ent->d_name) >= sizeof(item->name)) { skipped = true; continue; }
            struct stat st;
            if (stat(item->path, &st) != 0) { unreadable = true; continue; }
            if (S_ISDIR(st.st_mode) ? !book_comic_dir_has_images(item->path) : !S_ISREG(st.st_mode)) continue;
            if (st.st_size < 0 || (uint64_t)st.st_size > UINT32_MAX) { skipped = true; continue; }
            if (!shelf_reserve()) { truncated = true; break; }
            copy_text(item->name, sizeof(item->name), ent->d_name);
            item->search_match = read_pico_search_match(item->name, s_query);
            item->size = st.st_size;
            item->is_flash = roots[i].is_flash;
            book_progress_t p;
            item->has_progress = book_progress_load(item->path, item->size, &p);
            item->pct = item->has_progress ? p.pct : 0;
            item->recent = item->has_progress ? p.last_open_s : 0;
            s_shelf[s_count++] = candidate;
        }
        closedir(dir);
    }
    // 同路径重新出现也先完成旧清理，避免新阅读进度被后续重试擦掉。
    // Finish old cleanup even if the path reappears, before new reading can create progress.
    for (delete_retry_t* p = s_delete_retries; p; p = p->next) {
        int i = 0;
        while (i < s_count && strcmp(s_shelf[i].path, p->entry.path)) ++i;
        if (i == s_count) {
            if (!shelf_reserve()) { truncated = true; continue; }
            ++s_count;
        }
        s_shelf[i] = p->entry;
        s_shelf[i].selected = false;
        s_shelf[i].search_match = read_pico_search_match(p->entry.name, s_query);
    }
    sort_shelf(ctx);
    if (!n) copy_text(s_storage, sizeof(s_storage), "存储不可用，请检查 TF 卡");
    if (truncated) snprintf(s_shelf_warning, sizeof(s_shelf_warning), "内存不足，仅列 %d 本；释放后重扫", s_count);
    else if (unreadable) copy_text(s_shelf_warning, sizeof(s_shelf_warning), "部分目录或文件不可读，请检查后重扫");
    else if (skipped) copy_text(s_shelf_warning, sizeof(s_shelf_warning), "部分文件过大或名称过长，未列入");
    else if (s_pending_invalidated) copy_text(s_shelf_warning, sizeof(s_shelf_warning), "图书已更新，旧待保存进度已作废");
    if (!s_count && !unreadable && !truncated) copy_text(s_message, sizeof(s_message), "暂无图书，请传入 TXT / EPUB / CBZ / PDF");
    s_shelf_scanned = true;
    ESP_LOGI(TAG, "shelf books=%d roots=%d", s_count, n);
}

static void refresh_capacity(void) {
    book_store_root_t roots[2];
    int count = 0;
    s_storage[0] = 0;
    book_store_roots(roots, &count);
    for (int i = 0; i < count; ++i) {
        char line[64];
        snprintf(line, sizeof(line), "%s%s %.1f MB", i ? " · " : "", roots[i].is_flash ? "内置余" : "TF余", book_store_free_bytes(&roots[i]) / 1048576.0);
        strncat(s_storage, line, sizeof(s_storage) - strlen(s_storage) - 1);
    }
}
static void manage_apply(app_ctx_t* ctx) {
    if (!strcmp(s_path, s_managed.path)) free_book();
    esp_err_t err;
    if (s_delete_confirm && !s_file_removed) {
        delete_retry_t* retry = delete_retry_reserve(&s_managed);
        if (!retry) {
            copy_text(s_manage_message, sizeof(s_manage_message), "内存不足，无法保留删除重试记录");
            s_clear_confirm = false;
            return;
        }
        bool removed = false;
        err = book_store_delete(s_managed.path, &removed);
        if (removed) {
            retry->entry.removed = true;
            s_file_removed = true;
            pending_discard(s_managed.path);
            book_store_notify_changed();
            s_store_revision = book_store_revision();
            for (int i = 0; i < s_count; ++i) if (!strcmp(s_shelf[i].path, s_managed.path)) s_shelf[i].removed = true;
            refresh_capacity();
        } else delete_retry_discard(s_managed.path);
    } else {
        pending_discard(s_managed.path);
        err = book_progress_forget(s_managed.path);
    }
    s_clear_confirm = false;
    if (err != ESP_OK) {
        copy_text(s_manage_message, sizeof(s_manage_message), s_file_removed ?
                  "文件已删除，进度清理失败，请重试" : s_delete_confirm ?
                  "文件删除失败，请检查存储后重试" : "进度清理失败，请重新尝试");
        return;
    }
    delete_retry_discard(s_managed.path);
    s_view = SHELF;
    int write = 0, leaf = ctx->leaf;
    for (int i = 0; i < s_count; ++i) {
        if (!strcmp(s_shelf[i].path, s_managed.path)) {
            if (s_file_removed) continue;
            s_shelf[i].has_progress = false; s_shelf[i].pct = 0; s_shelf[i].recent = 0;
        }
        s_shelf[write++] = s_shelf[i];
    }
    s_count = write;
    sort_shelf(ctx);
    ctx->leaf = leaf < leaves() ? leaf : leaves() - 1;
}

/* ---- 输入与生命周期 / Input and lifecycle ---- */
static void sensor_set(app_ctx_t* ctx, bool on) {
    memset(&s_shake, 0, sizeof(s_shake));
    if (!ctx->sensor_ready) return;
    if (on) {
        if (!s_sensor_saved) {
            s_sensor_config = *sc7a20h_get_config(ctx->acc);
            s_sensor_saved = true;
        }
        sc7a20h_sensor_config_t config = s_sensor_config;
        config.odr = SC7A20H_ODR_100;
        config.fs = SC7A20H_FS_2G;
        s_sensor_on = sc7a20h_apply_config(ctx->acc, &config) == ESP_OK &&
            sc7a20h_activity_config(ctx->acc, BOOK_SHAKE_THS_MG, BOOK_SHAKE_DUR) == ESP_OK;
        if (!s_sensor_on) {
            sc7a20h_aoi_cfg_t off = {0};
            sc7a20h_aoi_config(ctx->acc, SC7A20H_AOI2, &off);
            sc7a20h_apply_config(ctx->acc, &s_sensor_config);
            s_sensor_saved = false;
            read_pico_sensor_sleep(ctx->acc);
        }
    } else {
        sc7a20h_aoi_cfg_t off = {0};
        sc7a20h_aoi_config(ctx->acc, SC7A20H_AOI2, &off);
        if (s_sensor_saved) sc7a20h_apply_config(ctx->acc, &s_sensor_config);
        s_sensor_saved = false;
        read_pico_sensor_sleep(ctx->acc);
        s_sensor_on = false;
    }
}
/* ---- AJie 阅读增强 / AJie reader extras ---- */
static void set_toast(app_ctx_t* ctx, const char* msg) {
    copy_text(s_toast, sizeof(s_toast), msg);
    s_toast_until_ms = ctx->now_ms + BOOK_TOAST_MS;
}
// 书库里当前这本之后第一本没读完的（按书库的最近/书名排序，绕回开头）。
// The first unfinished book after this one in library order (recent or title), wrapping around.
static void find_next_book(void) {
    s_next_path[0] = s_next_title[0] = 0;
    if (!ajie_library_count()) ajie_library_scan();
    int n = ajie_library_count(), cur = -1;
    for (int i = 0; i < n; ++i) if (!strcmp(ajie_library_at(i)->path, s_path)) { cur = i; break; }
    for (int k = 1; k <= n; ++k) {
        const aj_book_t* b = ajie_library_at((cur + k + n) % n);
        if (!b || !strcmp(b->path, s_path) || (b->has_progress && b->pct >= 100)) continue;
        copy_text(s_next_path, sizeof(s_next_path), b->path);
        copy_text(s_next_title, sizeof(s_next_title), b->title);
        return;
    }
}
static app_redraw_t show_end_card(app_ctx_t* ctx) {
    s_auto_step = 0;
    s_toolbar = s_sheet = false;
    s_end_card = true;
    s_end_sync = false;
    s_toast[0] = 0;
    // 末页 percent() 已是 100；立刻落盘，统计关书时也按 100 报。/ percent() is 100 on the last page; save now and report 100 at close.
    save_progress();
    s_stats_pct = 100;
    find_next_book();
    invalidate_prep();
    ESP_LOGI(TAG, "end of book, next=%s", s_next_path[0] ? s_next_path : "-");
    (void)ctx;
    return APP_REDRAW_PAGE;
}
// 回书架：直开模式回来源页，否则回官方书架。/ Leave to the shelf: direct mode returns to the origin, otherwise the official shelf.
static app_redraw_t leave_book(app_ctx_t* ctx) {
    save_progress();
    free_book();
    s_view = SHELF;
    if (s_direct_mode) { ctx->request_return = true; return APP_REDRAW_NONE; }
    scan_shelf(ctx);
    return APP_REDRAW_PAGE;
}
static app_redraw_t open_next(app_ctx_t* ctx) {
    char path[BOOK_STORE_PATH_MAX];
    copy_text(path, sizeof(path), s_next_path);
    s_end_card = false;
    if (!path[0]) return APP_REDRAW_PAGE;
    if (open_book(ctx, path)) return APP_REDRAW_FULL;
    char msg[sizeof(s_message)];
    copy_text(msg, sizeof(msg), s_message[0] ? s_message : "这本书打不开");
    if (s_text) { set_toast(ctx, msg); return APP_REDRAW_PAGE; }  // 旧书还开着 / The old book is still open
    if (s_direct_mode) { ajie_toast_set(msg); s_view = SHELF; ctx->request_return = true; return APP_REDRAW_NONE; }
    s_view = SHELF;
    scan_shelf(ctx);
    copy_text(s_message, sizeof(s_message), msg);
    return APP_REDRAW_PAGE;
}
// 当前页有书签就删，没有就加（记页首偏移和一小段正文）。/ Remove the current page's bookmark, or add one (page-start offset plus a snippet).
static app_redraw_t toggle_bookmark(app_ctx_t* ctx) {
    if (!s_text || !book_layout_page_count()) return APP_REDRAW_NONE;
    uint32_t lo, hi;
    page_span(s_page, &lo, &hi);
    int found = ajie_bookmarks_find((uint16_t)s_chapter, lo, hi);
    esp_err_t err;
    if (found >= 0) {
        err = ajie_bookmarks_remove(found);
        set_toast(ctx, err == ESP_OK ? "已删除书签" : "已删除书签（卡不可写，仅本次有效）");
    } else {
        aj_bookmark_t b = { .chapter = (uint16_t)s_chapter, .pct = (uint8_t)percent(s_page), .byte_off = lo };
        ajie_bookmark_snippet(s_text, s_text_len, lo, b.snippet, sizeof(b.snippet));
        err = ajie_bookmarks_add(&b);
        set_toast(ctx, err == ESP_OK ? "已加书签" : err == ESP_ERR_NO_MEM ? "书签满了，每本最多 64 个" :
                       "已加书签（卡不可写，仅本次有效）");
    }
    invalidate_prep();
    return s_toolbar ? APP_REDRAW_PAGE : paint_reading(ctx, MODE_GL16);
}
// 截图存当前正文（不带工具栏和提示）。/ Screenshot the current page without the toolbar or toast.
static app_redraw_t take_screenshot(app_ctx_t* ctx) {
    s_toolbar = false;
    s_toast[0] = 0;
    read_pico_sd_info_t sd = {0};
    read_pico_sd_get_info(&sd);
    if (!sd.present || !sd.mounted) { set_toast(ctx, "没有可用的 TF 卡，无法截图"); return paint_reading(ctx, MODE_GL16); }
    lock_draw();
    draw_reader(ctx->fb, s_page, false);
    unlock_draw();
    char name[64], msg[96];
    esp_err_t err = aj_rx_screenshot(ctx->fb, name, sizeof(name));
    if (err == ESP_OK) snprintf(msg, sizeof(msg), "已截图 %s", name);
    else snprintf(msg, sizeof(msg), "截图失败，请检查 TF 卡");
    set_toast(ctx, msg);
    return paint_reading(ctx, MODE_GL16);
}
/* ---- AJie 选词、划线、书摘、全书搜索 / AJie selection, highlights, notes and full-book search ----
 * 交互参考 KOReader：正文长按选中手指下的词（英文按单词边界，中文从长按处起取两字），不松手拖动可扩选；
 * 松手弹出卡片：查本地词书释义、加入生词本、划线、批注、全书搜索这个词，“少一字/多一字”微调。
 * 划线在正文里画实心黑下划线（有批注的末尾加小方块）；搜索结果点了跳过去，命中反白到下次翻页。
 * Interaction after KOReader: a long press selects the word under the finger (English by word boundaries, Chinese two
 * characters from the press), dragging without lifting extends it; lifting shows a card to look up the local word
 * books, add to the vocabulary book, highlight, annotate or search the book, with "one less/more" adjustments.
 * Highlights draw a solid black underline (a small square ends one with a note); a tapped search result jumps there
 * and the match stays inverted until the next page turn. */
static bool sel_buffers(void) {
    if (!s_selb) s_selb = heap_caps_calloc(1, sizeof(*s_selb), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_selb != NULL;
}
static size_t u8_next(size_t off) {
    if (off >= s_text_len) return s_text_len;
    unsigned char c = (unsigned char)s_text[off];
    size_t n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
    return off + n > s_text_len ? s_text_len : off + n;
}
static size_t u8_prev(size_t off) {
    if (!off) return 0;
    do --off; while (off && ((unsigned char)s_text[off] & 0xc0) == 0x80);
    return off;
}
static uint32_t u8_cp(size_t off) {
    const unsigned char* p = (const unsigned char*)s_text + off;
    if (p[0] < 0x80) return p[0];
    if (p[0] < 0xe0) return (uint32_t)(p[0] & 31) << 6 | (p[1] & 63);
    if (p[0] < 0xf0) return (uint32_t)(p[0] & 15) << 12 | (uint32_t)(p[1] & 63) << 6 | (p[2] & 63);
    return (uint32_t)(p[0] & 7) << 18 | (uint32_t)(p[1] & 63) << 12 | (uint32_t)(p[2] & 63) << 6 | (p[3] & 63);
}
static bool word_byte(size_t off) {
    unsigned char c = (unsigned char)s_text[off];
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '\'' || c == '-';
}
// 能组成中文词的字：不是空白、标点和 ASCII。/ Characters that can form a Chinese word: not blanks, punctuation or ASCII.
static bool han_char(size_t off) {
    uint32_t c = u8_cp(off);
    if (c < 0x80) return false;
    if ((c >= 0x2000 && c <= 0x206f) || (c >= 0x3000 && c <= 0x303f) || (c >= 0xfe30 && c <= 0xfe4f) ||
        (c >= 0xff00 && c <= 0xff0f) || (c >= 0xff1a && c <= 0xff20) || (c >= 0xff3b && c <= 0xff40) ||
        (c >= 0xff5b && c <= 0xff65) || c == 0x00a0 || c == 0x00b7) return false;
    return true;
}
static void page_bytes(size_t* lo, size_t* hi) {
    *lo = book_layout_page_start_offset(s_page);
    *hi = s_page + 1 < book_layout_page_count() ? book_layout_page_start_offset(s_page + 1) : s_text_len;
    if (*hi > s_text_len) *hi = s_text_len;
}
// 把 off 处的英文词整个圈进来。/ Grow to the whole English word at off.
static void word_bounds(size_t off, size_t plo, size_t phi, size_t* lo, size_t* hi) {
    *lo = off;
    while (*lo > plo && word_byte(*lo - 1)) --*lo;
    *hi = off;
    while (*hi < phi && word_byte(*hi)) ++*hi;
    // 词首尾的撇号和连字符不要。/ Drop apostrophes and hyphens at the ends.
    while (*lo < *hi && (s_text[*lo] == '\'' || s_text[*lo] == '-')) ++*lo;
    while (*hi > *lo && (s_text[*hi - 1] == '\'' || s_text[*hi - 1] == '-')) --*hi;
    if (*hi <= *lo) { *lo = off; *hi = u8_next(off); }
}
static void sel_extract(void) {
    size_t o = 0;
    bool space = false;
    for (size_t i = s_sel_lo; i < s_sel_hi && o + 5 < sizeof(s_selb->text);) {
        size_t n = u8_next(i) - i;
        unsigned char c = (unsigned char)s_text[i];
        if (c < 0x20) { if (!space && o) s_selb->text[o++] = ' '; space = true; i += n; continue; }
        space = false;
        memcpy(s_selb->text + o, s_text + i, n);
        o += n;
        i += n;
    }
    while (o && s_selb->text[o - 1] == ' ') --o;
    s_selb->text[o] = 0;
    // 全是 ASCII 就按词调整（可以跨几个词）。/ All ASCII adjusts by words (it may span several).
    s_sel_word = o > 0;
    for (size_t i = s_sel_lo; i < s_sel_hi; ++i) if ((unsigned char)s_text[i] >= 0x80) { s_sel_word = false; break; }
}
// 只有一个英文词才去查词典。/ Look up the dictionary only for a single English word.
static bool sel_single_word(void) {
    if (!s_sel_word || s_sel_hi - s_sel_lo >= 48) return false;
    for (size_t i = s_sel_lo; i < s_sel_hi; ++i) if (!word_byte(i)) return false;
    return true;
}
// 选区是一小段中日文（不含标点和换行），值得去成语库/日语词书里精确查一次。
// A short CJK selection (no punctuation or newlines) worth one exact lookup in the idiom file / Japanese books.
static size_t ctx_window(size_t off, size_t plo, size_t phi, size_t* base);
static bool sel_cjk_candidate(void) {
    if (s_sel_word || s_sel_hi <= s_sel_lo || s_sel_hi - s_sel_lo > 24) return false;
    for (size_t i = s_sel_lo; i < s_sel_hi; i = u8_next(i)) {
        if ((unsigned char)s_text[i] < 0x80 || !han_char(i)) return false;
    }
    // 四字（成语）或日文上下文才值得查；普通中文两字没有词库，不弹“查词中”。
    // Only four characters (an idiom) or Japanese context are worth a lookup; ordinary Chinese pairs have no lexicon.
    if (s_sel_hi - s_sel_lo == 12) return true;
    size_t base = 0, len = ctx_window(s_sel_lo, book_layout_page_start_offset(s_page), s_text_len, &base);
    return book_lex_has_kana(s_text + base, len);
}
// 页内一小段上下文（给取词用）。/ A short window of the page text for word picking.
static size_t ctx_window(size_t off, size_t plo, size_t phi, size_t* base) {
    size_t a = off > plo + 30 ? off - 30 : plo;
    while (a < off && ((unsigned char)s_text[a] & 0xc0) == 0x80) ++a;
    size_t b = off + 48 < phi ? off + 48 : phi;
    while (b > off && b < phi && ((unsigned char)s_text[b] & 0xc0) == 0x80) --b;
    *base = a;
    return b - a;
}
// 中日文长按取词：成语库 / 日语词书的最长词，否则日文字种连续段；中文没命中返回 false（按默认两字）。
// CJK long-press picking: the longest idiom / Japanese-book word, else a Japanese script run; false for unmatched
// Chinese (the caller keeps the two-character default).
static bool cjk_pick(size_t off, size_t plo, size_t phi, size_t* lo, size_t* hi) {
    s_lex_ok = false;
    size_t base = 0, len = ctx_window(off, plo, phi, &base);
    size_t l = 0, h = 0;
    if (book_lex_find(s_text + base, len, off - base, &l, &h, s_selb->phon, sizeof(s_selb->phon), s_selb->mean, sizeof(s_selb->mean))) {
        *lo = base + l; *hi = base + h;
        s_lex_ok = true; s_lex_lo = *lo; s_lex_hi = *hi;
        return true;
    }
    if (book_lex_script_run(s_text + base, len, off - base, &l, &h)) {
        *lo = base + l; *hi = base + h;
        return true;
    }
    return false;
}
typedef struct { int top, count; EpdRect last; int baseline, px; } span_acc_t;
static void span_first(EpdRect span, int baseline, int px, void* user) {
    span_acc_t* a = user;
    if (!a->count++) a->top = span.y;
    a->last = span; a->baseline = baseline; a->px = px;
}
static void span_invert(EpdRect span, int baseline, int px, void* user) {
    (void)baseline; (void)px;
    aj_rx_invert(user, (EpdRect){span.x - 2, span.y - 2, span.width + 4, span.height + 4});
}
typedef struct { uint8_t* fb; span_acc_t acc; } mark_ctx_t;
static void span_mark(EpdRect span, int baseline, int px, void* user) {
    mark_ctx_t* m = user;
    aj_rm_underline(m->fb, span, baseline, px);
    span_first(span, baseline, px, &m->acc);
}
// 画本页的划线（预渲染也画）；live 时再画搜索反白、选区反白和卡片。
// Draw this page's highlights (preparation too); when live also the search inversion, the selection and the card.
static void draw_marks_overlay(uint8_t* fb, size_t page, bool live) {
    const EpdRect body = body_rect();
    if (ajie_hl_offsets_valid()) {
        uint32_t lo, hi;
        page_span(page, &lo, &hi);
        for (int i = 0; i < ajie_hl_count(); ++i) {
            const aj_hl_t* n = ajie_hl_at(i);
            if (n->ch != s_chapter || n->off >= hi || n->off + n->len <= lo) continue;
            mark_ctx_t m = {fb, {0}};
            book_layout_text_spans(page, body, n->off, n->off + n->len, span_mark, &m);
            if (m.acc.count && n->note[0] && n->off + n->len <= hi) aj_rm_note_mark(fb, m.acc.last, m.acc.baseline, m.acc.px);
        }
    }
    if (!live) return;
    if (s_flash_ch == (int)s_chapter && s_flash_page == page) book_layout_text_spans(page, body, s_flash_lo, s_flash_hi, span_invert, fb);
    if (s_sel && s_selb) {
        book_layout_text_spans(page, body, s_sel_lo, s_sel_hi, span_invert, fb);
        if (!s_sel_drag) {
            aj_rm_card_t c = {
                .text = s_selb->text, .phon = s_sel_dict == 2 ? s_selb->phon : NULL,
                .mean = s_sel_dict == 2 ? s_selb->mean : s_selb->ctx, .info = s_selb->info,
                .note = s_sel_mark >= 0 ? ajie_hl_at(s_sel_mark)->note : NULL,
                .marked = s_sel_mark >= 0, .word = s_sel_word, .top = s_sel_top, .in_vocab = s_sel_vocab,
            };
            aj_rm_draw_card(fb, &c);
        }
    }
}
static bool overlay_live(void) { return s_sel || s_flash_ch >= 0 || s_note_card; }
static void sel_sentence(char* out, size_t cap);

// 选区变了：重算文字、卡片位置和压着的划线。/ The selection changed: recompute the text, card place and overlapped highlight.
static void sel_changed(void) {
    sel_extract();
    span_acc_t a = {0};
    book_layout_text_spans(s_page, body_rect(), s_sel_lo, s_sel_hi, span_first, &a);
    const EpdRect body = body_rect();
    // 选区在下半屏就把卡片放上面。/ A selection in the lower half puts the card on top.
    s_sel_top = a.count && a.top > body.y + body.height / 2;
    s_sel_mark = ajie_hl_find((uint16_t)s_chapter, (uint32_t)s_sel_lo, (uint32_t)s_sel_hi);
    sel_sentence(s_selb->ctx, sizeof(s_selb->ctx));
    s_selb->info[0] = 0;
    s_sel_dict = 0;
    s_sel_vocab = s_selb->text[0] && ajie_vocab_has(s_selb->text);
    if (sel_single_word()) {
        s_sel_dict = 1;
        copy_text(s_selb->info, sizeof(s_selb->info), "查词中…");
    } else if (s_lex_ok && s_sel_lo == s_lex_lo && s_sel_hi == s_lex_hi) {
        s_sel_dict = 2;  // 长按时词典已经给出读音和释义 / The lexicon already gave the reading and meaning at the press
    } else if (sel_cjk_candidate()) {
        s_sel_dict = 1;
        copy_text(s_selb->info, sizeof(s_selb->info), "查词中…");
    } else if (s_sel_mark >= 0) copy_text(s_selb->info, sizeof(s_selb->info), "这段已划线");
    if (s_sel_vocab && !s_selb->info[0]) copy_text(s_selb->info, sizeof(s_selb->info), "已在生词本");
}
static app_redraw_t sel_paint(app_ctx_t* ctx, enum EpdDrawMode mode) {
    invalidate_prep();
    s_sel_draw_ms = ctx->now_ms;
    return paint_reading(ctx, mode);
}
static void sel_close(void) {
    s_sel = s_sel_drag = false;
    s_sel_dict = 0;
    s_sel_mark = -1;
    s_sel_vocab = s_lex_ok = false;
}
// 长按正文：选中手指下的词并进入拖动扩选；没打到字返回 false。/ Long press: select the word under the finger and
// start drag-extending; false when no text was hit.
static bool sel_begin(app_ctx_t* ctx, int x, int y) {
    if (!s_text || !book_layout_page_count() || !sel_buffers()) return false;
    lock_draw();
    size_t off = book_layout_text_at(s_page, body_rect(), x, y);
    unlock_draw();
    if (off == SIZE_MAX || off >= s_text_len) return false;
    size_t plo, phi;
    page_bytes(&plo, &phi);
    if (off < plo || off >= phi) return false;
    size_t lo = off, hi = u8_next(off);
    if (word_byte(off)) word_bounds(off, plo, phi, &lo, &hi);
    else if (han_char(off)) {
        // 成语 / 日语词书里的最长词；日文按字种连续段；其余中文先取两字，拖动或“多一字”再加。
        // The longest idiom / Japanese-book word; Japanese by script run; other Chinese starts with two characters,
        // and drag or "one more" adds.
        if (!cjk_pick(off, plo, phi, &lo, &hi) && hi < phi && han_char(hi)) hi = u8_next(hi);
    } else s_lex_ok = false;
    s_sel_lo = s_sel_alo = lo;
    s_sel_hi = s_sel_ahi = hi;
    s_sel = true;
    s_sel_drag = ctx->touch && ctx->touch->touched;
    s_auto_step = 0;
    s_flash_ch = -1;
    s_toolbar = false;
    sel_changed();
    ESP_LOGI(TAG, "select %u..%u drag=%d", (unsigned)lo, (unsigned)hi, s_sel_drag);
    return true;
}
// 按住拖动：选区从起始词延伸到手指下的字（英文延到整词）。/ Dragging: extend from the first word to the glyph under the
// finger (whole words for English).
static app_redraw_t sel_drag_tick(app_ctx_t* ctx) {
    const bool down = ctx->touch && ctx->touch->touched;
    if (!down) {
        s_sel_drag = false;
        sel_changed();
        return sel_paint(ctx, MODE_GL16);
    }
    if (ctx->now_ms - s_sel_draw_ms < 120) return APP_REDRAW_NONE;
    lock_draw();
    size_t off = book_layout_text_at(s_page, body_rect(), ctx->touch->x, ctx->touch->y);
    unlock_draw();
    size_t plo, phi;
    page_bytes(&plo, &phi);
    if (off == SIZE_MAX || off < plo || off >= phi) return APP_REDRAW_NONE;
    size_t lo = s_sel_alo, hi = s_sel_ahi, a = off, b = u8_next(off);
    if (word_byte(off)) word_bounds(off, plo, phi, &a, &b);
    if (a < lo) lo = a;
    if (b > hi) hi = b;
    if (lo == s_sel_lo && hi == s_sel_hi) return APP_REDRAW_NONE;
    s_sel_lo = lo;
    s_sel_hi = hi;
    // 拖动中只刷正文（DU，二值快显），松手再整块 GL16。/ While dragging refresh the body with DU; GL16 after lifting.
    return sel_paint(ctx, MODE_DU);
}
// “少一字 / 多一字”：英文按词。/ "One less / one more": by words for English.
static void sel_adjust(int dir) {
    size_t plo, phi;
    page_bytes(&plo, &phi);
    if (dir > 0) {
        if (s_sel_hi >= phi) return;
        size_t h = s_sel_hi;
        if (s_sel_word) {
            while (h < phi && !word_byte(h) && s_text[h] != '\n' && (unsigned char)s_text[h] < 0x80) ++h;
            size_t a, b;
            if (h < phi && word_byte(h)) { word_bounds(h, plo, phi, &a, &b); h = b; }
            else h = u8_next(s_sel_hi);
        } else h = u8_next(h);
        s_sel_hi = h > phi ? phi : h;
    } else {
        size_t h = u8_prev(s_sel_hi);
        if (s_sel_word) {
            while (h > s_sel_lo && word_byte(h - 1)) --h;  // 到当前最后一个词的开头 / Start of the last word
            while (h > s_sel_lo && !word_byte(h - 1)) --h;  // 去掉前面的空白 / Trim the blanks before it
        }
        if (h > s_sel_lo) s_sel_hi = h;
    }
    sel_changed();
}
// 选区所在的一句话（给生词本当例句）。/ The sentence around the selection (an example for the vocabulary book).
static void sel_sentence(char* out, size_t cap) {
    size_t lo = s_sel_lo, hi = s_sel_hi;
    for (int k = 0; k < 60 && lo > 0; ++k) {
        size_t p = u8_prev(lo);
        uint32_t c = u8_cp(p);
        if (c == '\n' || c == '.' || c == '!' || c == '?' || c == 0x3002 || c == 0xff01 || c == 0xff1f) break;
        lo = p;
    }
    for (int k = 0; k < 80 && hi < s_text_len; ++k) {
        uint32_t c = u8_cp(hi);
        if (c == '\n') break;
        hi = u8_next(hi);
        if (c == '.' || c == '!' || c == '?' || c == 0x3002 || c == 0xff01 || c == 0xff1f) break;
    }
    char tmp[300];
    size_t n = 0;
    for (size_t i = lo; i < hi && n + 5 < sizeof(tmp);) {
        size_t step = u8_next(i) - i;
        unsigned char c = (unsigned char)s_text[i];
        if (c < 0x20) tmp[n++] = ' ';
        else { memcpy(tmp + n, s_text + i, step); n += step; }
        i += step;
    }
    tmp[n] = 0;
    char* t = tmp;
    while (*t == ' ') ++t;
    char full[480];
    if (book_chapter_count() > 1) snprintf(full, sizeof(full), "%s ——《%s》第%u章第%u页", t, s_book_title,
                                           (unsigned)s_chapter + 1, (unsigned)s_page + 1);
    else snprintf(full, sizeof(full), "%s ——《%s》第%u页", t, s_book_title, (unsigned)s_page + 1);
    copy_text(out, cap, full);  // 按字符边界截断 / Cut on a character boundary
}
static app_redraw_t sel_card_refresh(app_ctx_t* ctx) {
    invalidate_prep();
    lock_draw(); draw_reader(ctx->fb, s_page, true); unlock_draw();
    s_area = aj_rm_card_rect(s_sel_top);
    s_area.x -= 8; s_area.y -= 8; s_area.width += 16; s_area.height += 16;
    s_mode = MODE_GL16;
    return APP_REDRAW_AREA;
}
// 待查的词：真去查（扫词书可能要一两秒），查完只刷卡片。/ A pending word: look it up (scanning may take a second or
// two), then refresh only the card.
static app_redraw_t sel_lookup_tick(app_ctx_t* ctx) {
    int64_t t0 = esp_timer_get_time();
    bool has_dict = false;
    bool found;
    if (!s_sel_word && (unsigned char)s_selb->text[0] >= 0x80) {
        // 中日文：成语库 / 日语词书精确查。/ CJK: exact lookup in the idiom file / Japanese books.
        size_t base = 0, clen = ctx_window(s_sel_lo, book_layout_page_start_offset(s_page), s_text_len, &base);
        found = book_lex_lookup(s_selb->text, book_lex_has_kana(s_text + base, clen), s_selb->phon, sizeof(s_selb->phon),
                                s_selb->mean, sizeof(s_selb->mean));
        has_dict = true;
        s_sel_dict = found ? 2 : 3;
        copy_text(s_selb->info, sizeof(s_selb->info), found ? "" : "词典里没有这个词（可查成语、日语词书），可记进生词本");
        if (s_sel_vocab && !s_selb->info[0]) copy_text(s_selb->info, sizeof(s_selb->info), "已在生词本");
        return sel_card_refresh(ctx);
    }
    found = ajie_dict_lookup(s_selb->text, s_selb->phon, sizeof(s_selb->phon), s_selb->mean, sizeof(s_selb->mean), &has_dict);
    s_sel_dict = found ? 2 : 3;
    copy_text(s_selb->info, sizeof(s_selb->info), found ? (s_sel_mark >= 0 ? "这段已划线" : "") :
              has_dict ? "本地词书里没有这个词，可以先记进生词本" : "卡上没有词书（背单词里下载），只记词不查义");
    ESP_LOGI(TAG, "lookup found=%d dict=%d %lld ms", found, has_dict, (long long)((esp_timer_get_time() - t0) / 1000));
    return sel_card_refresh(ctx);
}
static app_redraw_t open_input(app_ctx_t* ctx, aj_rm_input_mode_t mode, const char* text) {
    if (!sel_buffers()) return APP_REDRAW_NONE;
    s_input_mode = mode;
    s_input_parent = s_view;
    copy_text(s_selb->input, mode == AJ_RM_IN_FIND ? AJ_FIND_QUERY + 1 : sizeof(s_selb->input), text ? text : "");
    s_view = INPUT;
    s_toolbar = false;
    (void)ctx;
    return APP_REDRAW_PAGE;
}
static app_redraw_t start_find(app_ctx_t* ctx, const char* query) {
    sel_close();
    s_flash_ch = -1;
    if (!ajie_find_begin(query)) { set_toast(ctx, "搜索词为空或内存不足"); s_view = READING; return paint_reading(ctx, MODE_GL16); }
    save_progress();
    s_view = FIND;
    ctx->leaf = 0;
    return APP_REDRAW_PAGE;
}
static const char* note_err(esp_err_t err, const char* ok) {
    return err == ESP_OK ? ok : err == ESP_ERR_NO_MEM ? "书摘满了，每本最多 256 条" : "已记下（卡不可写，仅本次有效）";
}
static void sel_new_note(aj_hl_t* n, const char* note) {
    memset(n, 0, sizeof(*n));
    n->ch = (uint16_t)s_chapter;
    n->pct = (uint8_t)percent(s_page);
    n->off = (uint32_t)s_sel_lo;
    n->len = (uint32_t)(s_sel_hi - s_sel_lo);
    copy_text(n->chap, sizeof(n->chap), s_title);
    copy_text(n->text, sizeof(n->text), s_selb->text);
    copy_text(n->note, sizeof(n->note), note ? note : "");
}
static app_redraw_t sel_action(app_ctx_t* ctx, int item) {
    switch (item) {
        case AJ_RM_C_VOCAB: {
            esp_err_t err = ajie_vocab_add(s_selb->text, s_sel_dict == 2 ? s_selb->phon : "",
                                           s_sel_dict == 2 ? s_selb->mean : "", s_selb->ctx);
            if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) s_sel_vocab = true;
            copy_text(s_selb->info, sizeof(s_selb->info), err == ESP_OK ? "已加入生词本，可在背单词里学" :
                      err == ESP_ERR_INVALID_STATE ? "生词本里已经有这个词" : "写入失败，请检查 TF 卡");
            return sel_card_refresh(ctx);
        }
        case AJ_RM_C_MARK: {
            esp_err_t err;
            const char* msg;
            if (s_sel_mark >= 0) { err = ajie_hl_remove(s_sel_mark); msg = note_err(err, "已删除划线"); }
            else {
                aj_hl_t* n = heap_caps_malloc(sizeof(*n), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (!n) return APP_REDRAW_NONE;
                sel_new_note(n, NULL);
                err = ajie_hl_add(n, NULL);
                free(n);
                msg = note_err(err, "已划线，工具栏「书摘」里可查看");
            }
            sel_close();
            set_toast(ctx, msg);
            return sel_paint(ctx, MODE_GL16);
        }
        case AJ_RM_C_NOTE:
            s_input_target = s_sel_mark;
            s_sel_drag = false;
            return open_input(ctx, AJ_RM_IN_NOTE, s_sel_mark >= 0 ? ajie_hl_at(s_sel_mark)->note : "");
        case AJ_RM_C_FIND: return start_find(ctx, s_selb->text);
        case AJ_RM_C_LESS: case AJ_RM_C_MORE:
            sel_adjust(item == AJ_RM_C_MORE ? 1 : -1);
            return sel_paint(ctx, MODE_GL16);
        default:
            sel_close();
            return sel_paint(ctx, MODE_GL16);
    }
}
// 批注写完：给已有划线改批注，或者连同选区新划一条。/ Note finished: update an existing highlight or add the selection with it.
static app_redraw_t input_note_done(app_ctx_t* ctx) {
    esp_err_t err;
    if (s_input_target >= 0) err = ajie_hl_set_note(s_input_target, s_selb->input);
    else {
        aj_hl_t* n = heap_caps_malloc(sizeof(*n), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!n) return APP_REDRAW_NONE;
        sel_new_note(n, s_selb->input);
        err = ajie_hl_add(n, NULL);
        free(n);
    }
    sel_close();
    s_view = READING;
    set_toast(ctx, note_err(err, "已保存批注"));
    invalidate_prep();
    return APP_REDRAW_PAGE;
}
static app_redraw_t input_tap(app_ctx_t* ctx, int x, int y) {
    int id = aj_rm_input_hit(x, y, s_input_mode, NULL);
    if (id < 0) return APP_REDRAW_NONE;
    size_t cap = s_input_mode == AJ_RM_IN_FIND ? AJ_FIND_QUERY + 1 : sizeof(s_selb->input);
    int r = aj_rm_input_apply(id, s_input_mode, s_selb->input, cap);
    if (r == AJ_RM_IN_NONE) return APP_REDRAW_NONE;
    if (r == AJ_RM_IN_EDIT) {
        render(ctx, ctx->fb);
        s_area = aj_rm_input_area();
        s_mode = MODE_DU;
        return APP_REDRAW_AREA;
    }
    if (r == AJ_RM_IN_CANCEL) {
        s_view = s_input_parent == FIND ? FIND : READING;
        if (s_view == READING && s_input_mode == AJ_RM_IN_NOTE) sel_close();
        invalidate_prep();
        return APP_REDRAW_PAGE;
    }
    if (s_input_mode == AJ_RM_IN_NOTE) return input_note_done(ctx);
    return start_find(ctx, s_selb->input);
}
static void find_row(int i, char* chap, size_t n, const char** ctx_text, int* pre, int* len, void* user) {
    (void)user;
    const aj_find_hit_t* h = ajie_find_at(i);
    if (!h) return;
    chapter_name(h->ch, chap, n);
    *ctx_text = h->ctx;
    *pre = h->pre;
    *len = h->len;
}
static void draw_find(app_ctx_t* ctx, uint8_t* fb) {
    ui_clear_page(fb);
    aj_rm_find_t f = {
        .query = ajie_find_query(), .scanned = ajie_find_scanned(), .chapters = ajie_find_chapters(),
        .count = ajie_find_count(), .leaf = ctx->leaf, .failed = ajie_find_failed(),
        .running = ajie_find_running(), .truncated = ajie_find_truncated(),
    };
    aj_rm_draw_find(fb, &f, find_row, NULL);
    ui_draw_menu_handle(fb, false);
}
// 跳到第 i 条搜索结果并反白命中。/ Jump to search hit i and invert the match.
static app_redraw_t find_jump(app_ctx_t* ctx, int i) {
    const aj_find_hit_t* h = ajie_find_at(i);
    if (!h) return APP_REDRAW_NONE;
    aj_find_hit_t hit = *h;
    save_progress();
    if (hit.ch != s_chapter || !s_text) {
        if (!load_chapter(ctx, hit.ch, hit.off, false)) return APP_REDRAW_PAGE;
    }
    lock_draw();
    while (!book_layout_complete() && book_layout_page_start_offset(book_layout_page_count()) <= hit.off)
        if (!book_layout_extend(4)) break;
    unlock_draw();
    s_page = book_layout_page_for_offset(hit.off);
    s_flash_ch = (int)s_chapter;
    s_flash_lo = hit.off;
    s_flash_hi = hit.off + hit.len;
    s_flash_page = s_page;
    s_view = READING;
    s_toolbar = false;
    save_progress();
    invalidate_prep();
    return APP_REDRAW_PAGE;
}
static app_redraw_t find_tap(app_ctx_t* ctx, int x, int y) {
    if (ui_rect_hit(aj_rm_find_edit_rect(), x, y)) {
        ajie_find_cancel();
        return open_input(ctx, AJ_RM_IN_FIND, ajie_find_query());
    }
    int nav = ui_bar_hit(x, y, 3);
    if (nav == 1) {
        if (ajie_find_running()) { ajie_find_cancel(); return APP_REDRAW_PAGE; }
        s_view = READING;
        invalidate_prep();
        return APP_REDRAW_PAGE;
    }
    if (nav == 0 || nav == 2) {
        int next = ctx->leaf + (nav == 0 ? -1 : 1);
        if (next >= 0 && next < leaves()) { ctx->leaf = next; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    for (int r = 0; r < AJ_RM_FIND_ROWS; ++r) if (ui_rect_hit(aj_rm_find_row_rect(r), x, y)) {
        int i = ctx->leaf * AJ_RM_FIND_ROWS + r;
        if (i < ajie_find_count()) { ajie_find_cancel(); return find_jump(ctx, i); }
    }
    return APP_REDRAW_NONE;
}
// 每轮扫一章；新结果落在当前屏才连列表一起刷。/ One chapter per tick; the list refreshes too only when new hits land on screen.
static app_redraw_t find_tick(app_ctx_t* ctx) {
    int before = ajie_find_count();
    // 扫完了整页 GL16 重画一次。/ Finished: one whole-page GL16 redraw.
    if (!ajie_find_step()) return APP_REDRAW_PAGE;
    int after = ajie_find_count();
    render(ctx, ctx->fb);
    int lo = ctx->leaf * AJ_RM_FIND_ROWS, hi = lo + AJ_RM_FIND_ROWS;
    bool rows = after != before && before < hi && after > lo;
    EpdRect st = aj_rm_find_status_rect();
    s_area = rows ? (EpdRect){0, st.y, UI_LOCK_WIDTH, UI_BAR_TOP - st.y} : st;
    s_mode = MODE_DU;
    return APP_REDRAW_AREA;
}
static void notes_row(int i, char* main, size_t mn, char* sub, size_t sn, char* right, size_t rn, void* user) {
    (void)user;
    const aj_hl_t* n = ajie_hl_at(i);
    if (!n) return;
    snprintf(main, mn, "%s", n->text);
    if (n->note[0]) snprintf(sub, sn, "批注：%s", n->note);
    else snprintf(sub, sn, "%s", n->chap[0] ? n->chap : "");
    if (i == s_note_confirm) snprintf(right, rn, "再长按删除");
    else snprintf(right, rn, "%u%%", (unsigned)n->pct);
}
static app_redraw_t notes_jump(app_ctx_t* ctx, int i) {
    const aj_hl_t* p = ajie_hl_at(i);
    if (!p) return APP_REDRAW_NONE;
    uint16_t ch = p->ch;
    uint32_t off = p->off;
    save_progress();
    size_t chapter = ch < book_chapter_count() ? ch : 0;
    if (load_chapter(ctx, chapter, off, false)) { s_view = READING; s_toolbar = false; save_progress(); }
    s_note_confirm = -1;
    return APP_REDRAW_PAGE;
}
static void auto_stop(void) { s_auto_step = 0; }
bool app_book_auto_turn_active(void) { return s_auto_step > 0 && s_view == READING && s_text; }
// user=false 是自动翻页和晃动（不播动画）。呈现由 turn_present 按阅读刷新方式一步落定，仿真翻页时先播卷页。
// user=false is auto-turn and shake (no animation). turn_present lands the page in one step per refresh mode, playing
// the curl first when it is on.
static app_redraw_t turn_page_by(app_ctx_t* ctx, int dir, bool user) {
    if (!s_text || s_clear_confirm || s_sheet || s_end_card) return APP_REDRAW_NONE;
    s_note_card = false;  // 翻页就收起注释卡 / Turning closes the note card
    s_turn_t0_us = esp_timer_get_time();
    // 拖动中的卷页已经留过旧页；点按要在换页前留住屏上的帧。/ A drag already kept the old page; a tap keeps the
    // panel's frame before the page changes.
    if (!s_curl_on) {
        if (!user) s_old_valid = false;
        else if (!s_old_valid) snapshot_old(ctx);  // 按下时没预留（按键翻页等）/ Not kept at touch-down (key turns etc.)
    }
    const size_t chapter_before = s_chapter;
    if (dir > 0 && s_page + 1 >= book_layout_page_count() && !book_layout_complete()) {
        const int64_t pt0 = esp_timer_get_time();
        lock_draw();
        const int64_t pt1 = esp_timer_get_time();
        invalidate_prep();
        bool ok = book_layout_extend(2);
        unlock_draw();
        ESP_LOGI(TAG, "reader time sync extend in turn: lock wait %lld ms, layout %lld ms", (long long)((pt1 - pt0) / 1000),
                 (long long)((esp_timer_get_time() - pt1) / 1000));
        if (!ok) {
            free_book(); s_view = SHELF; ctx->leaf = 0;
            copy_text(s_message, sizeof(s_message), "排版失败：内存不足或章节过长");
            return APP_REDRAW_PAGE;
        }
    }
    bool changed = true;
    if (dir > 0 && s_page + 1 < book_layout_page_count()) ++s_page;
    else if (dir < 0 && s_page) --s_page;
    // 翻页换章：典型章节 30~90 ms 就排完，不再先推一次“正在加载和排版…”提示（那一推要 ~70 ms 且让屏幕多闪一下）。
    // A chapter change by turning: typical chapters lay out in 30-90 ms, so skip the "loading and laying out" hint push
    // (about 70 ms and an extra flash); a slow chapter just takes a moment.
    else if (dir > 0 && s_chapter + 1 < book_chapter_count()) { save_progress(); const bool q = s_quiet_load; s_quiet_load = true; changed = load_chapter(ctx, s_chapter + 1, 0, false); s_quiet_load = q; }
    else if (dir < 0 && s_chapter) { save_progress(); const bool q = s_quiet_load; s_quiet_load = true; changed = load_chapter(ctx, s_chapter - 1, 0, true); s_quiet_load = q; }
    else if (dir > 0 && book_layout_complete()) return show_end_card(ctx);
    else return APP_REDRAW_NONE;
    if (!changed) { s_view = s_text ? TOC : SHELF; ctx->leaf = s_text ? s_chapter / BOOK_TOC_ROWS : 0; return APP_REDRAW_PAGE; }
    s_toolbar = false;
    s_toast[0] = 0;
    s_flash_ch = -1;
    if (user) note_page_gap(ctx->now_ms, s_last_turn_ms);
    s_last_turn_ms = ctx->now_ms;
    s_auto_last_ms = ctx->now_ms;
    ajie_stats_on_page(ctx->now_ms, s_latest_path, (int)percent(s_page));
    plan_refresh();
    // 整屏刷新间隔（每页/3/6/10/从不）：到了就整屏 GC16 闪一次；换章（可关）也闪一次。
    // Full-refresh interval (1/3/6/10/never): flash GC16 when due; a chapter change (optional) flashes too.
    const int every = aj_rx_flash_every();
    s_chapter_turn = s_chapter != chapter_before;
    s_full = (every > 0 && ++s_flash_count >= every) || (s_chapter_turn && aj_rx_chapter_flash());
    if (s_full) s_flash_count = 0;
    if (s_unsaved < 8) ++s_unsaved;
    // 每 8 页存一次进度（写 NVS/卡，偶发几十毫秒，是 turn 偶发高值的来源之一，单独打点）。
    // Progress is saved every 8 pages (NVS/card write, occasionally tens of ms - one source of turn spikes; logged).
    if (s_unsaved >= 8 && !s_save_failed) {
        const int64_t ts = esp_timer_get_time();
        save_progress();
        ESP_LOGI(TAG, "reader time turn save %lld ms", (long long)((esp_timer_get_time() - ts) / 1000));
    }
    ESP_LOGI(TAG, "turn chapter=%u page=%u/%u pct=%u", (unsigned)s_chapter, (unsigned)s_page + 1, (unsigned)book_layout_page_count(), percent(s_page));
    log_heap("turn");
    app_redraw_t r = paint_reading(ctx, MODE_GL16);
    s_turn_pending = r == APP_REDRAW_AREA;
    s_turn_anim = user;
    s_turn_vdir = book_layout_vertical() ? -dir : dir;
    return r;
}
static app_redraw_t turn_page(app_ctx_t* ctx, int dir) { return turn_page_by(ctx, dir, true); }
// 连翻 n 页：本章内的前 n-1 页只改页号、不画，最后一页走一次完整翻页（只渲染、只刷一次）；碰到章尾章首就停在那里再翻。
// Turn n pages: the first n-1 steps inside the chapter only move the page number (no painting); the last goes through one full turn (one render, one refresh).
static app_redraw_t turn_pages(app_ctx_t* ctx, int dir, int n) {
    if (!s_text || s_clear_confirm || s_sheet || s_end_card) return APP_REDRAW_NONE;
    while (n > 1) {
        if (dir > 0 && s_page + 1 < book_layout_page_count()) ++s_page;
        else if (dir < 0 && s_page) --s_page;
        else break;
        --n;
    }
    return turn_page_by(ctx, dir, true);
}
static app_redraw_t resize_text(app_ctx_t* ctx, int dir) {
    int next = s_px + dir * BOOK_PX_STEP;
    if (next < BOOK_PX_MIN || next > BOOK_PX_MAX) return APP_REDRAW_NONE;
    size_t off = book_layout_page_start_offset(s_page);
    save_progress();
    lock_draw();
    invalidate_prep();
    int old = s_px;
    if (!book_layout_build_blocks(s_text, s_text_len, s_blocks, s_block_count, body_rect(), next)) {
        bool restored = book_layout_build_blocks(s_text, s_text_len, s_blocks, s_block_count, body_rect(), old);
        unlock_draw();
        if (!restored) {
            free_book();
            s_view = SHELF;
            copy_text(s_message, sizeof(s_message), "排版失败，请重新扫描并打开图书");
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    s_px = next;
    s_page = book_layout_page_for_offset(off);
    s_layout_rect = body_rect();
    unlock_draw();
    app_settings_set_book_px(s_px);
    save_progress();
    s_size_settle_ms = ctx->now_ms + BOOK_SIZE_SETTLE_MS;
    return paint_reading(ctx, MODE_DU);
}
// 排版设置或页眉页脚改了：按新样式重排，停在原来那一段。先排到当前位置，其余页由 tick 分批补。
// Typesetting or header/footer changed: repaginate with the new style and stay on the same passage. Paginate up to
// the current position now; ticks fill in the rest.
static bool relayout(app_ctx_t* ctx) {
    if (!s_text) return false;
    size_t off = book_layout_page_start_offset(s_page);
    save_progress();
    lock_draw();
    invalidate_prep();
    apply_style();
    EpdRect body = body_rect();
    // 插图按版心大小解码，版心变了就重新解。/ Images are decoded to the body size; a new body needs new decodes.
    if (!rect_eq(body, s_layout_rect)) img_cache_clear();
    bool ok = book_layout_begin_blocks(s_text, s_text_len, s_blocks, s_block_count, body, s_px);
    while (ok && !book_layout_complete() && book_layout_page_start_offset(book_layout_page_count()) <= off)
        ok = book_layout_extend(2);
    if (ok) { s_page = book_layout_page_for_offset(off); s_layout_rect = body; s_predecode_page = -1; }
    unlock_draw();
    if (!ok) {
        free_book();
        s_view = SHELF;
        ctx->leaf = 0;
        copy_text(s_message, sizeof(s_message), "排版失败，请重新打开图书");
        return false;
    }
    save_progress();
    ESP_LOGI(TAG, "relayout body=%dx%d+%d+%d pages=%u page=%u", body.width, body.height, body.x, body.y,
             (unsigned)book_layout_page_count(), (unsigned)s_page + 1);
    return true;
}
static void goto_font(app_ctx_t* ctx) {
    // 通过注册表查找，不引用另一个页面符号。/ Find via registry without referencing another page symbol.
    for (int i = 0; i < app_count(); ++i) {
        const app_desc_t* app = app_at(i);
        if (strstr(app->title, " Font")) { save_progress(); ctx->request_app = app; break; }
    }
}
static app_redraw_t manage_action(app_ctx_t* ctx, uint16_t x, uint16_t y) {
    int count = s_clear_confirm || s_file_removed ? 2 : 3;
    for (int i = 0; i < count; ++i) if (ui_rect_hit(manage_rect(i, count), x, y)) {
        if (s_clear_confirm) { if (!i) s_clear_confirm = false; else manage_apply(ctx); }
        else if (!i) s_view = SHELF;
        else if (s_file_removed) manage_apply(ctx);
        else { s_clear_confirm = true; s_delete_confirm = i == 2; s_manage_message[0] = 0; }
        break;
    }
    return APP_REDRAW_PAGE;
}
// 成功项退出选择，已删文件的失败项仅重试元数据。/ Deselect successes; removed-file failures retry metadata only.
static void batch_apply(app_ctx_t* ctx) {
    unsigned done = 0, failed = 0;
    int write = 0;
    for (int i = 0; i < s_count; ++i) {
        shelf_entry_t item = s_shelf[i];
        bool discard = false;
        if (item.selected) {
            if (!strcmp(s_path, item.path)) free_book();
            esp_err_t err;
            if (s_batch_delete && !item.removed) {
                delete_retry_t* retry = delete_retry_reserve(&item);
                if (!retry) { ++failed; s_shelf[write++] = item; continue; }
                bool removed = false;
                err = book_store_delete(item.path, &removed);
                if (removed) {
                    retry->entry.removed = true;
                    item.removed = true; pending_discard(item.path);
                    book_store_notify_changed(); s_store_revision = book_store_revision();
                } else delete_retry_discard(item.path);
            } else { pending_discard(item.path); err = book_progress_forget(item.path); }
            if (err == ESP_OK) {
                delete_retry_discard(item.path);
                ++done; item.selected = false; item.has_progress = false; item.pct = 0; item.recent = 0;
                discard = item.removed;
            } else ++failed;
        }
        if (!discard) s_shelf[write++] = item;
    }
    s_count = write;
    refresh_capacity();
    int leaf = ctx->leaf;
    sort_shelf(ctx);
    ctx->leaf = leaf < leaves() ? leaf : leaves() - 1;
    s_batch_confirm = false;
    snprintf(s_batch_message, sizeof(s_batch_message), "成功 %u 本，失败 %u 本%s", done, failed, failed ? "；所选可重试" : "");
}
static app_redraw_t batch_action(app_ctx_t* ctx, uint16_t x, uint16_t y) {
    if (s_batch_confirm) {
        if (ui_rect_hit(ui_row_rect(0, 2, 620, UI_BTN_H), x, y)) s_batch_confirm = false;
        else if (ui_rect_hit(ui_row_rect(1, 2, 620, UI_BTN_H), x, y)) batch_apply(ctx);
        return APP_REDRAW_PAGE;
    }
    for (int i = 0; i < 5; ++i) if (ui_rect_hit(batch_rect(i), x, y)) {
        if (!i) select_page(ctx->leaf);
        else if (i == 1) clear_selection();
        else if (i == 2) { clear_selection(); s_batch_message[0] = 0; scan_shelf(ctx); }
        else if (selected_count()) { s_batch_delete = i == 3; s_batch_confirm = true; }
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}
/* ---- AJie 阅读二期：功能页、方向、图片书 / AJie phase 2: More tab, orientation, picture books ---- */
// 换方向：版心变了就按原位置重排。/ Change orientation: repaginate in place when the body changes.
static void set_rot(app_ctx_t* ctx, int rot) {
    rot &= 3;
    if (rot == s_rot) return;
    curl_drop();
    s_old_valid = false;
    s_rot = rot;
    lock_draw(); invalidate_prep(); unlock_draw();
    if (s_text) { apply_style(); relayout(ctx); }
    ESP_LOGI(TAG, "orientation %d", s_rot * 90);
}
// 偏好里的方向（自动时用重力去抖后的方向）。/ Orientation from the preference (auto uses the debounced gravity one).
static int pref_rot(void) { return aj_more_rot() == AJ_RM_ROT_AUTO ? s_orient.stable : aj_more_rot(); }
// 简繁切换后从原文重读本章，停在同一处。/ After a conversion change, reload this chapter from the source in place.
static void reload_chapter(app_ctx_t* ctx) {
    if (!s_text) return;
    size_t off = book_layout_page_start_offset(s_page);
    save_progress();
    if (load_chapter(ctx, s_chapter, off, false)) save_progress();
}
// AJie：EPUB 注释弹窗。点在页内某个短链接文字（上标）附近，且它的 #目标在本章里，就弹出目标那一块的文字。
// AJie: EPUB footnote popup. A tap near a short link text on the page whose "#" target is in this chapter opens the text of
// the target's block.
typedef struct { int x0, y0, x1, y1; bool any; } fn_box_t;
static void fn_span(EpdRect span, int baseline, int px, void* user) {
    (void)baseline; (void)px;
    fn_box_t* b = user;
    if (!b->any) { b->x0 = span.x; b->y0 = span.y; b->x1 = span.x + span.width; b->y1 = span.y + span.height; b->any = true; return; }
    if (span.x < b->x0) b->x0 = span.x;
    if (span.y < b->y0) b->y0 = span.y;
    if (span.x + span.width > b->x1) b->x1 = span.x + span.width;
    if (span.y + span.height > b->y1) b->y1 = span.y + span.height;
}
static const fn_ref_t* s_fn_hit;
static bool fn_note_tap(app_ctx_t* ctx, int x, int y) {
    (void)ctx;
    s_fn_hit = NULL;
    if (!s_text || !s_fn_ref_count || !s_fn_anchor_count || s_comic) return false;
    lock_draw();
    const size_t lo = book_layout_page_start_offset(s_page), hi = book_layout_page_start_offset(s_page + 1);
    for (size_t i = 0; i < s_fn_ref_count && !s_fn_hit; ++i) {
        const fn_ref_t* r = &s_fn_refs[i];
        if (r->off < lo || r->off >= hi) continue;
        fn_box_t b = {0};
        book_layout_text_spans(s_page, body_rect(), r->off, r->off + r->len, fn_span, &b);
        // 上标字很小，命中区向外放宽一指的距离。/ Markers are tiny, so widen the hit area by about a finger.
        if (b.any && x >= b.x0 - 30 && x <= b.x1 + 30 && y >= b.y0 - 26 && y <= b.y1 + 26) s_fn_hit = r;
    }
    unlock_draw();
    if (!s_fn_hit) return false;
    // 目标要在本章里找得到。/ The target must exist in this chapter.
    for (size_t i = 0; i < s_fn_anchor_count; ++i) if (!strcmp(s_fn_anchors[i].id, s_fn_hit->id)) return true;
    s_fn_hit = NULL;
    return false;
}
static app_redraw_t fn_note_open(app_ctx_t* ctx) {
    (void)ctx;
    if (!s_fn_hit) return APP_REDRAW_NONE;
    size_t off = 0;
    bool found = false;
    for (size_t i = 0; i < s_fn_anchor_count && !found; ++i)
        if (!strcmp(s_fn_anchors[i].id, s_fn_hit->id)) { off = s_fn_anchors[i].off; found = true; }
    s_fn_hit = NULL;
    if (!found) return APP_REDRAW_NONE;
    // 目标所在的块：第一个结束位置在 off 之后的块。/ The target's block: the first block that ends after off.
    size_t b = 0;
    while (b < s_block_count && s_blocks[b].offset + s_blocks[b].len <= off) ++b;
    if (b >= s_block_count) return APP_REDRAW_NONE;
    // 目标块太短（只有返回箭头或编号）就接着取下一块。/ A target block that is only a back arrow or number continues with the next one.
    size_t n = 0;
    s_note_text[0] = 0;
    for (size_t k = b; k < s_block_count && k < b + 2 && n < sizeof(s_note_text) - 8; ++k) {
        if (k > b && s_blocks[b].len > 12) break;
        size_t len = s_blocks[k].len;
        if (len > sizeof(s_note_text) - 8 - n) len = sizeof(s_note_text) - 8 - n;
        // 不切断多字节字符。/ Do not split a multi-byte character.
        while (len && (((unsigned char)s_text[s_blocks[k].offset + len]) & 0xC0) == 0x80) --len;
        if (k > b && n < sizeof(s_note_text) - 2) s_note_text[n++] = ' ';
        memcpy(s_note_text + n, s_text + s_blocks[k].offset, len);
        n += len;
        s_note_text[n] = 0;
    }
    if (!n) return APP_REDRAW_NONE;
    s_note_card = true;
    invalidate_prep();
    lock_draw(); draw_reader(ctx->fb, s_page, true); s_cur_gray = s_draw_gray; unlock_draw();
    s_area = aj_rx_note_rect();
    s_mode = MODE_DU;
    s_reader_split = false;
    s_present_label = "note open";
    return APP_REDRAW_AREA;
}
static app_redraw_t more_action(app_ctx_t* ctx, int item) {
    switch (item) {
        case AJ_RX_S_VERT:
            aj_more_set_vertical(!aj_more_vertical());
            apply_style();
            relayout(ctx);
            return APP_REDRAW_PAGE;
        case AJ_RX_S_ZH:
            aj_more_cycle_zh();
            reload_chapter(ctx);
            return APP_REDRAW_PAGE;
        case AJ_RX_S_GLOSS:
            if (!aj_more_gloss()) {
                loading_detail(ctx, "正在载入词书…", "用背单词的六级/考研/雅思/托福/GRE 词书");
                lock_draw();
                int n = ajie_gloss_load();
                unlock_draw();
                if (!n) { set_toast(ctx, "卡上没有六级/考研等词书，请先在背单词里下载"); return APP_REDRAW_PAGE; }
                aj_more_set_gloss(true);
            } else {
                aj_more_set_gloss(false);
                lock_draw(); invalidate_prep(); ajie_gloss_free(); apply_style(); unlock_draw();
            }
            apply_style();
            relayout(ctx);
            return APP_REDRAW_PAGE;
        case AJ_RX_S_PLAN: {
            int days = aj_plan_next_days(aj_plan_days(s_path));
            aj_plan_set(s_path, days, (int)percent(s_page));
            aj_rx_sheet_set_plan(aj_plan_days(s_path));
            plan_refresh();
            invalidate_prep();
            if (days && !aj_plan_days(s_path)) set_toast(ctx, "还没对时，无法按天计划");
            return APP_REDRAW_PAGE;
        }
        case AJ_RX_S_ROT:
            aj_more_cycle_rot();
            s_sheet = false;
            if (aj_more_rot() == AJ_RM_ROT_AUTO) { s_orient = (aj_orient_t){.stable = s_rot, .candidate = -1}; s_orient_ms = 0; }
            else if (!s_shake_enabled) sensor_set(ctx, false);
            set_rot(ctx, pref_rot());
            return APP_REDRAW_FULL;
        case AJ_RX_S_TAPZONE:
            s_tz_edit = true;
            return overlay_paint(ctx, true, "tz open");
        case AJ_RX_S_LOCK:
            s_sheet = false;
            s_touch_lock = true;
            invalidate_prep();
            set_toast(ctx, "已锁定触摸：按键翻页，长按中键解锁");
            return APP_REDRAW_PAGE;
        default: return APP_REDRAW_NONE;
    }
}
// 图片书整屏重画（GL16；到整屏刷新间隔时 GC16）。/ Repaint a picture-book screen (GL16; GC16 at the full-refresh interval).
static app_redraw_t comic_paint(app_ctx_t* ctx) {
    render(ctx, ctx->fb);
    s_area = (EpdRect){0, 0, UI_LOCK_WIDTH, UI_LOCK_HEIGHT};
    s_mode = MODE_GL16;
    s_reader_split = false;
    s_turn_pending = false;
    return APP_REDRAW_AREA;
}
static app_redraw_t comic_turn(app_ctx_t* ctx, int dir) {
    s_turn_t0_us = esp_timer_get_time();
    lock_draw();
    const bool page_mode = !aj_cm_zoomed();
    const size_t before = aj_cm_page();
    int r = aj_cm_step(dir);
    unlock_draw();
    if (r == 0) {
        set_toast(ctx, dir > 0 ? "已是最后一页" : "已是第一页");
        if (dir > 0) { s_stats_pct = 100; comic_save(); }
        return comic_paint(ctx);
    }
    s_last_turn_ms = ctx->now_ms;
    s_toast[0] = 0;
    if (aj_cm_page() != before) {
        ajie_stats_on_page(ctx->now_ms, s_path, aj_cm_pct());
        plan_refresh();
        if (++s_comic_turns % 5 == 0) comic_save();
        const int every = aj_rx_flash_every();
        s_full = every > 0 && ++s_flash_count >= every;
        if (s_full) s_flash_count = 0;
    }
    (void)page_mode;
    ESP_LOGI(TAG, "comic page=%u/%u zoom=%d", (unsigned)aj_cm_page() + 1, (unsigned)aj_cm_pages(), aj_cm_zoomed());
    return comic_paint(ctx);
}
static app_redraw_t leave_book(app_ctx_t* ctx);
static app_redraw_t comic_menu_tap(app_ctx_t* ctx, int x, int y) {
    int item = aj_cm_menu_hit(x, y);
    if (item == -1) return APP_REDRAW_NONE;
    if (item == -2 || item == AJ_CM_M_CLOSE) { s_comic_menu = false; return comic_paint(ctx); }
    switch (item) {
        case AJ_CM_M_DIR: aj_more_set_comic_rtl(!aj_more_comic_rtl()); break;
        case AJ_CM_M_CROP:
            aj_more_set_comic_crop(!aj_more_comic_crop());
            lock_draw(); aj_cm_reload(); unlock_draw();
            break;
        case AJ_CM_M_BACK10: case AJ_CM_M_FWD10: {
            size_t p = aj_cm_page(), n = aj_cm_pages();
            size_t to = item == AJ_CM_M_BACK10 ? (p >= 10 ? p - 10 : 0) : (p + 10 < n ? p + 10 : n - 1);
            lock_draw(); aj_cm_goto(to); unlock_draw();
            comic_save();
            plan_refresh();
            break;
        }
        case AJ_CM_M_LOCK:
            s_comic_menu = false;
            s_touch_lock = true;
            set_toast(ctx, "已锁定触摸：按键翻页，长按中键解锁");
            break;
        case AJ_CM_M_SHELF: s_comic_menu = false; return leave_book(ctx);
        default: break;
    }
    return comic_paint(ctx);
}
// 图片书的手势：左右点翻页（日漫反向），中间放大，上下滑或长按开菜单。/ Picture-book gestures: side taps turn (reversed for
// manga), the middle zooms, a vertical swipe or long press opens the menu.
static app_redraw_t comic_gesture(app_ctx_t* ctx, const ui_gesture_event_t* ev) {
    s_pressed_control = -1;
    if (s_comic_menu) return ev->type == UI_GESTURE_TAP ? comic_menu_tap(ctx, ev->x0, ev->y0) : APP_REDRAW_NONE;
    const int fwd = aj_cm_rtl() ? -1 : 1;
    switch (ev->type) {
        case UI_GESTURE_TAP: {
            const int third = UI_LOCK_WIDTH / 3;
            if (ev->x0 >= third && ev->x0 < 2 * third) {
                lock_draw();
                bool z = aj_cm_zoom_toggle();
                unlock_draw();
                if (z) set_toast(ctx, "九宫格放大：左右点换块，点中间退出");
                return comic_paint(ctx);
            }
            return comic_turn(ctx, ev->x0 < third ? -fwd : fwd);
        }
        case UI_GESTURE_SWIPE_L: return comic_turn(ctx, fwd);
        case UI_GESTURE_SWIPE_R: return comic_turn(ctx, -fwd);
        case UI_GESTURE_SWIPE_U: case UI_GESTURE_SWIPE_D: case UI_GESTURE_LONG_PRESS:
            s_comic_menu = true;
            return comic_paint(ctx);
        default: return APP_REDRAW_NONE;
    }
}
bool app_book_touch_locked(void) { return s_touch_lock && s_view == READING && (s_text || s_comic); }
// 旋转后手势坐标与滑动方向。/ Gesture coordinates and swipe direction after rotation.
static void map_gesture(ui_gesture_event_t* ev) {
    int x0 = ev->x0, y0 = ev->y0, x = ev->x, y = ev->y;
    map_point(&x0, &y0);
    map_point(&x, &y);
    ev->x0 = (uint16_t)x0; ev->y0 = (uint16_t)y0; ev->x = (uint16_t)x; ev->y = (uint16_t)y;
    if (ev->type >= UI_GESTURE_SWIPE_L && ev->type <= UI_GESTURE_SWIPE_D) {
        int dx = x - x0, dy = y - y0;
        ev->type = abs(dx) >= abs(dy) ? (dx < 0 ? UI_GESTURE_SWIPE_L : UI_GESTURE_SWIPE_R)
                                     : (dy < 0 ? UI_GESTURE_SWIPE_U : UI_GESTURE_SWIPE_D);
    }
}
static app_redraw_t action_at(app_ctx_t* ctx, uint16_t x, uint16_t y) {
    if (s_resume_path[0]) {
        for (int i = 0; i < 2; ++i) if (ui_rect_hit(ui_row_rect(i, 2, 620, UI_BTN_H), x, y)) {
            return resume_choice(ctx, i != 0);
        }
        return APP_REDRAW_NONE;
    }
    if (s_view == MANAGE) return manage_action(ctx, x, y);
    if (s_view == SEARCH) {
        for (int i = 0; i < 45; ++i) if (ui_rect_hit(search_rect(i), x, y)) {
            app_redraw_t result = search_action(ctx, i);
            if (result == APP_REDRAW_AREA) { render(ctx, ctx->fb); s_area = (EpdRect){UI_MARGIN, 190, ui_content_width(), 850}; s_mode = MODE_DU; }
            return result;
        }
        return APP_REDRAW_NONE;
    }
    if (s_view == BULK) { app_redraw_t result = batch_action(ctx, x, y); if (result != APP_REDRAW_NONE) return result; }
    if (s_view == READING) {
        if (s_image_open) return close_image();
        if (s_note_card) { s_note_card = false; invalidate_prep(); return overlay_paint(ctx, false, "note close"); }
        if (s_end_card && s_end_sync) {
            int item = aj_rx_end_hit(x, y, false, NULL);
            if (item == AJ_RX_E_SHELF) return sync_jump(ctx);
            if (item == AJ_RX_E_STAY || item == -2) { s_end_card = s_end_sync = false; return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        }
        if (s_end_card) {
            int item = aj_rx_end_hit(x, y, s_next_path[0] != 0, NULL);
            if (item == AJ_RX_E_NEXT) return open_next(ctx);
            if (item == AJ_RX_E_SHELF) return leave_book(ctx);
            if (item == AJ_RX_E_STAY || item == -2) { s_end_card = false; return APP_REDRAW_PAGE; }
            return APP_REDRAW_NONE;
        }
        if (s_sheet && s_tz_edit) {
            // 点击分区编辑卡：点格子换动作，“完成”回到面板。/ Tap-zone editor: tap a cell to change its action, Done returns to the sheet.
            EpdRect r;
            const int it = aj_rx_tz_hit(x, y, &r);
            if (it == -1) return APP_REDRAW_NONE;
            invalidate_prep();
            if (it == -2 || it == 10) { s_tz_edit = false; return overlay_paint(ctx, false, "tz close"); }
            aj_rx_tz_apply(it);
            lock_draw(); draw_reader(ctx->fb, s_page, true); s_cur_gray = s_draw_gray; unlock_draw();
            s_area = it < 9 ? r : aj_rx_tz_rect();
            s_mode = MODE_DU;
            s_reader_split = false;
            s_present_label = "tz cell";
            return APP_REDRAW_AREA;
        }
        if (s_sheet) {
            EpdRect r;
            int item = aj_rx_sheet_hit(x, y, &r);
            if (item == -1) return APP_REDRAW_NONE;
            invalidate_prep();
            if (item == -2) { s_sheet = false; s_tz_edit = false; return overlay_paint(ctx, false, "sheet close"); }
            int done = aj_rx_sheet_apply(item);
            if (done & AJ_RX_SA_CLOSE) { s_sheet = false; s_tz_edit = false; return overlay_paint(ctx, false, "sheet close"); }
            if (done & AJ_RX_SA_APP) return more_action(ctx, item);
            // 阅读背景变了：整页重画，不重排。/ Reading background changed: redraw the whole page, no repagination.
            if (done & AJ_RX_SA_PAGE) return APP_REDRAW_PAGE;
            // 排版、页眉或页脚占位变了就重排，整页重画。/ Typesetting or header/footer space changed: repaginate and redraw.
            if ((done & AJ_RX_SA_LAYOUT) || !rect_eq(body_rect(), s_layout_rect)) {
                apply_style();
                if (!rect_eq(body_rect(), s_layout_rect) || (done & AJ_RX_SA_LAYOUT && item != AJ_RX_S_GUIDE)) relayout(ctx);
                return APP_REDRAW_PAGE;
            }
            // 只刷被点的那一行（或整张面板），页脚变了顺带差分刷页脚。/ Refresh the row (or sheet); the footer diff follows.
            lock_draw(); draw_reader(ctx->fb, s_page, true); s_cur_gray = s_draw_gray; unlock_draw();
            s_area = (done & AJ_RX_SA_SHEET) ? aj_rx_sheet_rect() : r;
            s_mode = MODE_DU;
            s_reader_split = (done & AJ_RX_SA_FOOTER) && aj_rx_footer_on();
            s_present_label = "sheet row";
            return APP_REDRAW_AREA;
        }
        if (ttf_font_is_builtin() && y < 140 && !s_toolbar && !rotated()) { goto_font(ctx); return APP_REDRAW_NONE; }
        if (s_toolbar) {
            int tool = aj_rx_toolbar_hit(x, y, NULL);
            if (tool == -2) return APP_REDRAW_NONE;
            if (tool >= 0) {
                invalidate_prep();
                switch (tool) {
                    case AJ_RX_T_TOC: save_progress(); s_view = TOC; ctx->leaf = s_chapter / BOOK_TOC_ROWS; break;
                    case AJ_RX_T_BOOKMARK: return toggle_bookmark(ctx);
                    case AJ_RX_T_NOTES: save_progress(); s_view = NOTES; ctx->leaf = 0; s_note_confirm = -1; break;
                    case AJ_RX_T_FIND:
                        // 上次的结果还在就先看结果（右上角可改词）。/ Show the last results if any (edit the query at the top right).
                        if (ajie_find_query()[0] && ajie_find_chapters()) { s_view = FIND; ctx->leaf = 0; break; }
                        return open_input(ctx, AJ_RM_IN_FIND, "");
                    case AJ_RX_T_SMALLER: case AJ_RX_T_BIGGER: return resize_text(ctx, tool == AJ_RX_T_SMALLER ? -1 : 1);
                    case AJ_RX_T_AUTO:
                        s_auto_step = (s_auto_step + 1) % AJ_RX_AUTO_STEPS;
                        s_auto_last_ms = ctx->now_ms;
                        return overlay_paint(ctx, true, "toolbar tile");
                    case AJ_RX_T_SHOT: return take_screenshot(ctx);
                    case AJ_RX_T_SETTINGS:
                        // 工具栏换成面板：两者都被完整驱动（收起的工具栏像素也在变），按落定方式推。
                        // Toolbar to sheet: both change, so land per mode (the toolbar's pixels revert too).
                        s_toolbar = false; s_sheet = true; aj_rx_sheet_reset(); aj_rx_sheet_set_plan(aj_plan_days(s_path));
                        return overlay_paint(ctx, false, "sheet open");
                    case AJ_RX_T_SHAKE:
                        s_shake_enabled = !s_shake_enabled; app_settings_set_book_shake(s_shake_enabled); sensor_set(ctx, s_shake_enabled);
                        return overlay_paint(ctx, true, "toolbar tile");
                    case AJ_RX_T_REFRESH: {
                        // 换到下一种阅读刷新方式，GC16 全刷一次（顺带当“强刷”）。/ Cycle the reader refresh mode and flash
                        // once with GC16 (doubling as the old "full refresh").
                        aj_rx_cycle_refresh();
                        char msg[48];
                        snprintf(msg, sizeof(msg), "刷新方式：%s", aj_rx_refresh_name(aj_rx_refresh()));
                        set_toast(ctx, msg);
                        ESP_LOGI(TAG, "reader refresh mode -> %s", refresh_label());
                        return APP_REDRAW_FULL;
                    }
                    default: return leave_book(ctx);
                }
                return APP_REDRAW_PAGE;
            }
            EpdRect track = seek_rect();
            if (ui_rect_hit(track, x, y)) {
                save_progress();
                uint32_t target = (uint64_t)(x - track.x) * book_total_bytes() / (track.width - 1);
                size_t ch = 0;
                while (ch + 1 < book_chapter_count() && book_chapter_byte_offset(ch + 1) <= target) ++ch;
                if (load_chapter(ctx, ch, 0, false)) {
                    uint32_t start = book_chapter_byte_offset(ch), end = chapter_end();
                    size_t off = end > start ? (uint64_t)(target - start) * s_text_len / (end - start) : 0;
                    s_page = book_layout_page_for_offset(off);
                    save_progress();
                }
                return APP_REDRAW_PAGE;
            }
        }
        // AJie：点在注释上标（EPUB 章内 #锚点链接的短文字）上，弹出注释卡。/ A tap on a footnote marker (short text of an
        // in-chapter "#" link in an EPUB) opens the note card.
        if (!s_toolbar && !rotated() && s_fn_ref_count && fn_note_tap(ctx, x, y)) return fn_note_open(ctx);
        // 插图只在中间三分之一点开预览，两侧照常翻页（整页大图也能点按翻页）。
        // Illustrations open the preview from the middle third only; the sides still turn pages, even on full-page images.
        // 横屏时 (x,y) 已换算成旋转后的坐标，分区按旋转后的宽度。/ When rotated (x,y) are already mapped; zones use the rotated width.
        const int vw = s_toolbar ? UI_LOCK_WIDTH : view_w();
        if (!s_toolbar && x >= vw / 3 && x < vw * 2 / 3) {
            lock_draw();
            size_t block = book_layout_image_at(s_page, body_rect(), x, y, NULL);
            unlock_draw();
            if (block != SIZE_MAX) return open_image(ctx, block);
        }
        // 点按分区：九宫格，每格的动作在阅读设置“点击分区”里改（默认 左列上页、右列下页、中间开关工具栏）；竖排从右往左，列镜像。
        // Tap zones: a 3x3 grid, each cell's action set in the reading sheet "tap zones" (default: left column back, right
        // column forward, middle toggles the toolbar); vertical text (right to left) mirrors the columns.
        const int vh = s_toolbar ? UI_LOCK_HEIGHT : view_h();
        int col = x * 3 / (vw > 0 ? vw : 1), row = y * 3 / (vh > 0 ? vh : 1);
        col = col < 0 ? 0 : col > 2 ? 2 : col;
        row = row < 0 ? 0 : row > 2 ? 2 : row;
        if (book_layout_vertical()) col = 2 - col;
        const int act = aj_rx_tz_action(col, row);
        // 仅滑动翻页：左右区的点击不翻页（防误触），中间区仍呼出工具栏。/ Swipe-only: taps in the turning zones do nothing; the middle zone still opens the toolbar.
        if (aj_rx_swipe_only() && (act == AJ_RX_TZ_PREV || act == AJ_RX_TZ_NEXT)) return APP_REDRAW_NONE;
        if (act == AJ_RX_TZ_PREV) return turn_page(ctx, -1);
        if (act == AJ_RX_TZ_NEXT) return turn_page(ctx, 1);
        if (act != AJ_RX_TZ_MENU) return APP_REDRAW_NONE;
        s_toolbar = !s_toolbar;
        invalidate_prep();
        // 只推变化像素：出现 8 帧跟随 DU（约 100 ms），收起按刷新方式落定（不再整屏 GL16 466 ms）。
        // Push changed pixels only: appear with the 8-frame follow DU (~100 ms), close landing per mode (no more whole GL16 466 ms).
        return overlay_paint(ctx, s_toolbar, s_toolbar ? "toolbar open" : "toolbar close");
    }
    if (s_view == SHELF || s_view == BULK) {
        if (ui_rect_hit(ui_row_rect(0, 3, 176, 72), x, y)) {
            s_filter = (s_filter + 1) % 3; clear_selection(); s_batch_message[0] = 0;
            sort_shelf(ctx);
            return APP_REDRAW_PAGE;
        }
        if (ui_rect_hit(ui_row_rect(1, 3, 176, 72), x, y)) {
            s_recent_sort = !s_recent_sort;
            sort_shelf(ctx);
            return APP_REDRAW_PAGE;
        }
        if (ui_rect_hit(ui_row_rect(2, 3, 176, 72), x, y)) { search_begin(); return APP_REDRAW_PAGE; }
        if (s_view == SHELF && s_save_failed && y >= UI_CONTENT_BOTTOM - UI_PX_CAPTION && y < UI_CONTENT_BOTTOM) {
            retry_progress();
            return APP_REDRAW_PAGE;
        }
    }
    if (IS_LIST(s_view)) {
        for (int tab = 0; tab < AJ_RX_TABS; ++tab) if (ui_rect_hit(aj_rx_tab_rect(tab), x, y)) {
            book_view_t want = tab == 2 ? NOTES : tab ? BOOKMARKS : TOC;
            s_note_confirm = -1;
            if (s_view != want) { s_view = want; ctx->leaf = tab ? 0 : (int)(s_chapter / BOOK_TOC_ROWS); s_message[0] = 0; }
            return APP_REDRAW_PAGE;
        }
    }
    int nav = ui_bar_hit(x, y, 3);
    if (nav == 0 || nav == 2) {
        int next = ctx->leaf + (nav == 0 ? -1 : 1);
        if (next >= 0 && next < leaves()) ctx->leaf = next;
        return APP_REDRAW_PAGE;
    }
    if (nav == 1) {
        s_message[0] = 0;
        if (IS_LIST(s_view) && s_text) { s_view = READING; s_toolbar = false; s_note_confirm = -1; }
        else { s_view = s_view == BULK ? SHELF : BULK; s_batch_confirm = false; }
        return APP_REDRAW_PAGE;
    }
    if (s_message[0] && !((s_view == SHELF || s_view == BULK) && s_visible_count)) return APP_REDRAW_NONE;
    int rows = IS_LIST(s_view) ? BOOK_TOC_ROWS : BOOK_ROWS;
    for (int row = 0; row < rows; ++row) if (ui_rect_hit(row_rect(row, IS_LIST(s_view)), x, y)) {
        int i = ctx->leaf * rows + row;
        if (s_view == NOTES) return i < ajie_hl_count() ? notes_jump(ctx, i) : APP_REDRAW_NONE;
        if (s_view == BOOKMARKS && i < ajie_bookmarks_count()) {
            // 跳到书签：按章节 + 页首偏移定位，与续读同一口径。/ Jump: chapter plus page-start offset, as resume does.
            aj_bookmark_t b = *ajie_bookmarks_at(i);
            save_progress();
            size_t ch = b.chapter < book_chapter_count() ? b.chapter : 0;
            if (load_chapter(ctx, ch, b.byte_off, false)) { s_view = READING; s_toolbar = false; save_progress(); }
            return APP_REDRAW_PAGE;
        }
        if (s_view == BULK && i < s_visible_count) toggle_selection(i);
        else if (s_view == SHELF && i < s_visible_count) {
            if (s_shelf[i].removed) {
                s_managed = s_shelf[i]; s_view = MANAGE; s_file_removed = s_delete_confirm = true; s_clear_confirm = false;
                copy_text(s_manage_message, sizeof(s_manage_message), "文件已删除，进度清理失败，请重试");
            } else open_book(ctx, s_shelf[i].path);
        }
        else if (s_view == TOC && i < book_chapter_count()) {
            save_progress();
            if (load_chapter(ctx, i, 0, false)) { s_view = READING; s_toolbar = false; save_progress(); }
        }
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}
static void on_enter(app_ctx_t* ctx) {
    ajie_library_release_cache();  // AJie：给解析书腾出 PSRAM / AJie: leave PSRAM for parsing
    s_resume_path[0] = 0;
    ensure_prep();
    s_view = SHELF;
    ctx->leaf = 0;
    s_count = 0;
    s_px = app_settings_book_px();
    s_scan_pending = true;
    s_direct_mode = s_direct_path[0] != 0;
    s_resume_pending = !s_direct_mode;
    // 传书页已停止并 join HTTP，安全注销且只丢弃对应路径的旧进度。
    // Transfer has stopped and joined HTTP; safely unregister only invalidated paths.
    pending_drop_invalidated();
    s_store_revision = book_store_revision();
    s_toolbar = s_clear_confirm = s_batch_confirm = false;
    s_sheet = s_end_card = s_swallow = s_key2_toggled = s_tz_edit = s_note_card = false;
    s_auto_step = 0;
    s_toast[0] = 0;
    aj_rx_prefs_load();
    aj_more_load();
    s_touch_lock = s_comic = s_comic_menu = false;
    s_plan_line[0] = 0;
    s_orient = (aj_orient_t){.stable = 0, .candidate = -1};
    s_orient_ms = 0;
    s_rot = aj_more_rot() == AJ_RM_ROT_AUTO ? 0 : aj_more_rot();
    book_layout_set_gloss(ajie_gloss_paragraph, NULL);
    apply_style();
    book_layout_set_image_drawer(draw_inline_image, NULL);
    book_layout_set_image_sizer(size_inline_image, NULL);
    curl_drop();
    s_old_valid = s_turn_pending = false;
    s_land_us = 0;
    s_shelf_scanned = s_direct_failed = false;
    log_heap("enter");
    s_pressed_control = -1;
    s_du_count = 0;
    s_full = false;
    s_size_settle_ms = 0;
    s_poll_ms = 0;
    copy_text(s_storage, sizeof(s_storage), "正在检测存储…");
    copy_text(s_message, sizeof(s_message), "正在扫描图书…");
    read_pico_sd_start_probe();
    s_shake_enabled = app_settings_book_shake();
    if (s_shake_enabled) sensor_set(ctx, true);
    // 直开提速：进页时就开书，第一次呈现（CLEAN）直接是正文，省掉书架扫描和一次整屏刷新。
    // 卡还在探测中时退回原来的路径（tick 里等探测完成再开）。
    // Faster direct open: open the book on entry so the first present (CLEAN) is already the page, skipping the shelf
    // scan and one full refresh. While the card is still probing, fall back to the old path (open from tick).
    if (s_direct_mode) {
        read_pico_sd_info_t sd = {0};
        bool sd_path = !strncmp(s_direct_path, "/sdcard/", 8);
        if (!sd_path || read_pico_sd_get_info(&sd) != ESP_ERR_NOT_FINISHED) {
            char path[BOOK_STORE_PATH_MAX];
            copy_text(path, sizeof(path), s_direct_path);
            s_direct_path[0] = 0;
            s_scan_pending = false;
            if (!open_book(ctx, path)) {
                ESP_LOGW(TAG, "direct open failed: %s", s_message);
                s_direct_failed = true;
            }
        }
    }
}
static void book_on_exit(app_ctx_t* ctx) {
    s_resume_path[0] = 0;
    s_pressed_control = -1;
    save_progress();
    sensor_set(ctx, false);
    lock_draw(); aj_rx_bg_release(); unlock_draw();
    // 先关书（结束统计会话），再把统计写回 NVS。/ Close the book (ending the stats session) before flushing stats to NVS.
    free_book();
    ajie_kosync_reader_exit();
    s_direct_mode = false;
    ajie_stats_flush();
    free(s_shelf);
    s_shelf = NULL;
    s_shelf_capacity = 0;
    s_count = s_visible_count = 0;
    // A5：不再 vTaskDelete 可能持锁的任务：先请它自己退出并等到它退出，再释放缓冲和信号量。
    // A5: never vTaskDelete a task that may hold the lock; ask it to exit, wait, then free buffers and semaphores.
    prep_stop();
    lock_draw();
    free(s_next_fb);
    s_next_fb = NULL;
    curl_free();
    ajie_gloss_free();
    unlock_draw();
    s_touch_lock = false;
    s_rot = 0;
    if (s_prep_done) { vSemaphoreDelete(s_prep_done); s_prep_done = NULL; }
    if (s_draw_lock) { vSemaphoreDelete(s_draw_lock); s_draw_lock = NULL; }
    ui_menu_handle_set_enabled(true);
    log_heap("exit");
}
// 先停止使用旧卡句柄与字体预渲染，主循环随后切换内置字体。
// Stop old-card handles and font preparation before the loop switches to the builtin font.
static void book_on_media_lost(app_ctx_t* ctx) {
    s_resume_path[0] = 0;
    lock_draw();
    save_progress();
    free_book();
    unlock_draw();
    s_view = SHELF;
    s_count = s_visible_count = 0;
    ctx->leaf = 0;
    s_toolbar = s_clear_confirm = s_batch_confirm = false;
    s_pressed_control = -1;
    s_scan_pending = true;
    s_resume_pending = false;
    s_du_count = 0;
    s_size_settle_ms = 0;
    copy_text(s_storage, sizeof(s_storage), "TF 卡已移除");
    copy_text(s_message, sizeof(s_message), "已停止阅读，正在检查内置图书");
}
// 控件编号仅用于保持按下与抬起命中同一个目标。/ IDs pair a press with release on the same control.
static int control_at(app_ctx_t* ctx, uint16_t x, uint16_t y, EpdRect* rect) {
    if (s_resume_path[0]) {
        for (int i = 0; i < 2; ++i) {
            *rect = ui_row_rect(i, 2, 620, UI_BTN_H);
            if (ui_rect_hit(*rect, x, y)) return 700 + i;
        }
        return -1;
    }
    if (s_view == SEARCH) {
        for (int i = 0; i < 45; ++i) { *rect = search_rect(i); if (ui_rect_hit(*rect, x, y)) return 500 + i; }
        return -1;
    }
    if (s_view == BULK && s_batch_confirm) {
        for (int i = 0; i < 2; ++i) { *rect = ui_row_rect(i, 2, 620, UI_BTN_H); if (ui_rect_hit(*rect, x, y)) return 600 + i; }
        return -1;
    }
    if (s_view == BULK) for (int i = 0; i < 5; ++i) { *rect = batch_rect(i); if (ui_rect_hit(*rect, x, y)) return 610 + i; }
    if (s_view == MANAGE) {
        int count = s_clear_confirm || s_file_removed ? 2 : 3;
        for (int i = 0; i < count; ++i) {
            *rect = manage_rect(i, count);
            if (ui_rect_hit(*rect, x, y)) return s_clear_confirm ? 300 + i : s_file_removed && i == 1 ? 403 : 400 + i;
        }
        return -1;
    }
    if (s_clear_confirm) {
        for (int i = 0; i < 2; ++i) {
            *rect = ui_row_rect(i, 2, 610, UI_BTN_H);
            if (ui_rect_hit(*rect, x, y)) return 300 + i;
        }
        return -1;
    }
    if (s_view == READING) {
        if (s_end_card) { int i = aj_rx_end_hit(x, y, !s_end_sync && s_next_path[0] != 0, rect); return i >= 0 ? 900 + i : -1; }
        if (s_sheet) { int i = aj_rx_sheet_hit(x, y, rect); return i >= 0 ? 800 + i : -1; }
        if (s_toolbar) {
            int i = aj_rx_toolbar_hit(x, y, rect);
            if (i >= 0) return 200 + i;
        }
        if (!s_toolbar && x >= view_w() / 3 && x < view_w() * 2 / 3) {
            lock_draw();
            size_t block = book_layout_image_at(s_page, body_rect(), x, y, rect);
            unlock_draw();
            if (block != SIZE_MAX) return 1000 + (int)block;
        }
        return -1;
    }
    for (int i = 0; i < 3; ++i) {
        *rect = ui_bar_rect(i, 3);
        if (ui_rect_hit(*rect, x, y)) return 100 + i;
    }
    if (s_view == SHELF || s_view == BULK) {
        for (int i = 0; i < 3; ++i) {
            *rect = ui_row_rect(i, 3, 176, 72);
            if (ui_rect_hit(*rect, x, y)) return 110 + i;
        }
        *rect = (EpdRect){UI_MARGIN, UI_CONTENT_BOTTOM - UI_PX_CAPTION, ui_content_width(), UI_PX_CAPTION};
        if (s_view == SHELF && s_save_failed && ui_rect_hit(*rect, x, y)) return 113;
    }
    if (IS_LIST(s_view)) for (int i = 0; i < AJ_RX_TABS; ++i) {
        *rect = aj_rx_tab_rect(i);
        if (ui_rect_hit(*rect, x, y)) return 120 + i;
    }
    if (s_message[0] && !((s_view == SHELF || s_view == BULK) && s_visible_count)) return -1;
    int rows = IS_LIST(s_view) ? BOOK_TOC_ROWS : BOOK_ROWS;
    int count = s_view == TOC ? (int)book_chapter_count() : s_view == BOOKMARKS ? ajie_bookmarks_count() :
                s_view == NOTES ? ajie_hl_count() : s_visible_count;
    for (int row = 0; row < rows && ctx->leaf * rows + row < count; ++row) {
        *rect = row_rect(row, IS_LIST(s_view));
        if (ui_rect_hit(*rect, x, y)) return row;
    }
    return -1;
}
static app_redraw_t paint_control(app_ctx_t* ctx, EpdRect rect) {
    render(ctx, ctx->fb);
    s_area = rect;
    s_mode = MODE_DU;
    return APP_REDRAW_AREA;
}
static app_redraw_t gesture_event(app_ctx_t* ctx, const ui_gesture_event_t* ev_in) {
    const ui_gesture_event_t* ev = ev_in;
    // AJie：锁定触摸时阅读页不响应任何触摸，点一下最多每 3 秒提示一次。/ AJie: with touch locked the reading page ignores
    // all touches; a tap shows the hint at most every 3 s.
    if (app_book_touch_locked()) {
        s_drag.armed = false;
        s_pressed_control = -1;
        if (ev->type == UI_GESTURE_TAP && ctx->now_ms - s_lock_hint_ms > 3000) {
            s_lock_hint_ms = ctx->now_ms;
            set_toast(ctx, "触摸已锁定，长按中键解锁");
            return s_comic ? comic_paint(ctx) : paint_reading(ctx, MODE_GL16);
        }
        return APP_REDRAW_NONE;
    }
    s_ripple_ox = ev_in->x0; s_ripple_oy = ev_in->y0; s_ripple_o_ms = ctx->now_ms;  // 水波纹的圆心 / Ripple centre
    if (s_comic && s_view == READING) return comic_gesture(ctx, ev);
    // 横屏正文（没有工具栏/面板时）把坐标换到旋转后的版面。/ Rotated reading without overlays maps to the rotated page.
    ui_gesture_event_t mapped;
    if (rotated() && s_view == READING && s_text && !s_toolbar && !s_sheet && !s_end_card && !s_image_open && !s_sel) {
        mapped = *ev_in;
        map_gesture(&mapped);
        ev = &mapped;
    }
    // 跟手翻页：抬手、取消或长按都结束跟踪；跟上了就按距离翻页或取消。
    // Follow turn: release, cancel or long press ends tracking; if following, turn or cancel by distance.
    if (ev->type != UI_GESTURE_PRESS && s_drag.armed) {
        bool active = s_drag.active;
        s_drag.armed = false;
        if (active) { s_pressed_control = -1; return drag_release(ctx, ev); }
    }
    if (s_image_open) {
        s_pressed_control = -1;
        return ev->type == UI_GESTURE_TAP ? close_image() : APP_REDRAW_NONE;
    }
    // AJie：选词卡片、搜索结果和键盘页自己处理触摸（拖动扩选由 on_tick 跟踪）。
    // AJie: the selection card, search results and keyboard handle touches themselves (on_tick tracks drag-extending).
    if (s_view == READING && s_sel && s_text) {
        s_pressed_control = -1;
        if (ev->type == UI_GESTURE_PRESS || s_sel_drag) return APP_REDRAW_NONE;
        if (ev->type == UI_GESTURE_LONG_PRESS) {
            // 卡片外再长按：重新选。/ Another long press outside the card selects again.
            if (aj_rm_card_hit(ev->x0, ev->y0, s_sel_top, NULL) == -2 && sel_begin(ctx, ev->x0, ev->y0))
                return sel_paint(ctx, s_sel_drag ? MODE_DU : MODE_GL16);
            return APP_REDRAW_NONE;
        }
        if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
        int item = aj_rm_card_hit(ev->x0, ev->y0, s_sel_top, NULL);
        if (item == -1) return APP_REDRAW_NONE;
        if (item == -2) { sel_close(); return sel_paint(ctx, MODE_GL16); }
        return sel_action(ctx, item);
    }
    if ((s_view == FIND || s_view == INPUT) && s_text) {
        s_pressed_control = -1;
        if (ev->type == UI_GESTURE_TAP) return s_view == FIND ? find_tap(ctx, ev->x0, ev->y0) : input_tap(ctx, ev->x0, ev->y0);
        if (s_view == FIND && (ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_D)) {
            int next = ctx->leaf + (ev->type == UI_GESTURE_SWIPE_U ? 1 : -1);
            if (next >= 0 && next < leaves()) { ctx->leaf = next; return APP_REDRAW_PAGE; }
        }
        return APP_REDRAW_NONE;
    }
    // 自动翻页中任何触摸都先停下，这次触摸本身不再翻页或开工具栏。
    // Any touch stops auto turning first; that touch does nothing else.
    if (ev->type == UI_GESTURE_PRESS) {
        s_swallow = false;
        if (app_book_auto_turn_active() && !s_toolbar && !s_sheet && !s_end_card && !s_image_open) {
            auto_stop();
            s_swallow = true;
            s_pressed_control = -1;
            return APP_REDRAW_NONE;
        }
    } else if (s_swallow) {
        s_swallow = false;
        set_toast(ctx, "已停止自动翻页");
        return s_view == READING && s_text ? paint_reading(ctx, MODE_GL16) : APP_REDRAW_PAGE;
    }
    EpdRect start_rect = {0}, end_rect = {0};
    int start = control_at(ctx, ev->x0, ev->y0, &start_rect);
    int end = control_at(ctx, ev->x, ev->y, &end_rect);
    if (ev->type == UI_GESTURE_PRESS) {
        // AJie 画的阅读页与列表不画按下态。/ AJie-drawn reading and list screens have no pressed state.
        if (start >= 1000 || s_view == READING || IS_LIST(s_view)) {
            s_pressed_control = -1;
            // rd4：手指一按下就把屏上的帧留作卷页旧页（约 415 KB 拷贝），抬手翻页时少一步；没翻页时下一次呈现作废它。
            // rd4: keep the panel frame as the curl's old page as soon as the finger lands (a ~415 KB copy), one step
            // less when the tap turns; any other present voids it.
            if (drag_arm(ctx, ev) && !s_old_valid) {
                const int64_t t0 = esp_timer_get_time();
                snapshot_old(ctx);
                ESP_LOGI(TAG, "reader time press prewarm %lld ms", (long long)((esp_timer_get_time() - t0) / 1000));
            }
            return APP_REDRAW_NONE;
        }
        s_pressed_control = start;
        return start >= 0 ? paint_control(ctx, start_rect) : APP_REDRAW_NONE;
    }
    bool decorated = s_pressed_control >= 0;
    s_pressed_control = -1;
    if (ev->type == UI_GESTURE_LONG_PRESS && start == end && s_view == NOTES && start >= 0 && start < BOOK_TOC_ROWS) {
        // 长按书摘行：第一次标出来，再长按一次才删（批注是自己写的，别误删）。
        // Long-press a notes row: the first marks it, a second one deletes (notes are the reader's own writing).
        int i = ctx->leaf * BOOK_TOC_ROWS + start;
        if (i < ajie_hl_count()) {
            if (s_note_confirm != i) { s_note_confirm = i; return APP_REDRAW_PAGE; }
            esp_err_t err = ajie_hl_remove(i);
            s_note_confirm = -1;
            set_toast(ctx, err == ESP_OK ? "已删除书摘" : "已删除书摘（卡不可写，仅本次有效）");
            if (ctx->leaf >= leaves()) ctx->leaf = leaves() - 1;
            invalidate_prep();
            return APP_REDRAW_PAGE;
        }
    }
    if (ev->type == UI_GESTURE_LONG_PRESS && start == end && s_view == BOOKMARKS && start >= 0 && start < BOOK_TOC_ROWS) {
        // 长按书签行删除。/ Long-press a bookmark row to delete it.
        int i = ctx->leaf * BOOK_TOC_ROWS + start;
        if (i < ajie_bookmarks_count()) {
            esp_err_t err = ajie_bookmarks_remove(i);
            set_toast(ctx, err == ESP_OK ? "已删除书签" : "已删除书签（卡不可写，仅本次有效）");
            if (ctx->leaf >= leaves()) ctx->leaf = leaves() - 1;
            invalidate_prep();
            return APP_REDRAW_PAGE;
        }
    }
    if (ev->type == UI_GESTURE_LONG_PRESS && start == end && !s_sheet && !s_end_card) {
        if (s_view == SHELF && start >= 0 && start < BOOK_ROWS && !s_clear_confirm) {
            s_managed = s_shelf[ctx->leaf * BOOK_ROWS + start];
            s_view = MANAGE;
            s_clear_confirm = false;
            s_delete_confirm = s_file_removed = s_managed.removed;
            copy_text(s_manage_message, sizeof(s_manage_message), s_file_removed ? "文件已删除，进度清理失败，请重试" : "");
            return APP_REDRAW_PAGE;
        }
        if (s_view == READING && !s_toolbar && !s_clear_confirm && ui_rect_hit(body_rect(), ev->x0, ev->y0)) {
            // AJie：长按正文选词（打到字才算）；没打到字仍进目录。横屏不选词。/ AJie: long press selects a word when it hits
            // text; otherwise contents. No selection when rotated.
            if (!rotated() && sel_begin(ctx, ev->x0, ev->y0)) return sel_paint(ctx, s_sel_drag ? MODE_DU : MODE_GL16);
            save_progress();
            s_view = TOC;
            ctx->leaf = s_chapter / BOOK_TOC_ROWS;
            return APP_REDRAW_PAGE;
        }
    }
    if (ev->type == UI_GESTURE_TAP && !s_scan_pending) {
        if (start >= 0 && start == end) {
            app_redraw_t result = action_at(ctx, ev->x0, ev->y0);
            return result != APP_REDRAW_NONE || !decorated ? result : paint_control(ctx, start_rect);
        }
        if (start < 0 && end < 0 && s_view == READING && !s_clear_confirm)
            return action_at(ctx, ev->x0, ev->y0);
    }
    if (!s_clear_confirm && !s_scan_pending && !s_resume_path[0]) {
        if (s_view == READING && !s_toolbar && !s_sheet && !s_end_card && ui_rect_hit(body_rect(), ev->x0, ev->y0)) {
            const int fwd = book_layout_vertical() ? -1 : 1;
            if (ev->type == UI_GESTURE_SWIPE_L) return turn_page(ctx, fwd);
            if (ev->type == UI_GESTURE_SWIPE_R) return turn_page(ctx, -fwd);
        } else if ((s_view == SHELF || IS_LIST(s_view) || (s_view == BULK && !s_batch_confirm)) &&
                   (ev->type == UI_GESTURE_SWIPE_U || ev->type == UI_GESTURE_SWIPE_D)) {
            int next = ctx->leaf + (ev->type == UI_GESTURE_SWIPE_U ? 1 : -1);
            if (next >= 0 && next < leaves()) { ctx->leaf = next; return APP_REDRAW_PAGE; }
        }
    }
    return decorated ? paint_control(ctx, start_rect) : APP_REDRAW_NONE;
}
static app_redraw_t on_key(app_ctx_t* ctx, int key) {
    s_pressed_control = -1;
    s_key2_toggled = false;
    // AJie：锁定时只认翻页键；中键短按提示怎么解锁。/ AJie: while locked only the turn keys work; a short middle press hints.
    if (app_book_touch_locked()) {
        if (key == UI_KEY_1 || key == UI_KEY_3) {
            int dir = key == UI_KEY_1 ? -1 : 1;
            return s_comic ? comic_turn(ctx, dir) : turn_page(ctx, dir);
        }
        set_toast(ctx, "长按中键解锁触摸");
        return s_comic ? comic_paint(ctx) : paint_reading(ctx, MODE_GL16);
    }
    if (s_comic && s_view == READING) {
        if (key == UI_KEY_2) { s_comic_menu = !s_comic_menu; return comic_paint(ctx); }
        if (s_comic_menu) { s_comic_menu = false; return comic_paint(ctx); }
        if (key == UI_KEY_1 || key == UI_KEY_3) return comic_turn(ctx, key == UI_KEY_1 ? -1 : 1);
        return APP_REDRAW_NONE;
    }
    if (s_image_open && (key == UI_KEY_1 || key == UI_KEY_2 || key == UI_KEY_3)) return close_image();
    if (s_resume_path[0]) {
        if (key == UI_KEY_1 || key == UI_KEY_3) {
            return resume_choice(ctx, key == UI_KEY_3);
        }
        if (key == UI_KEY_2) { s_resume_path[0] = 0; ctx->request_menu = true; }
        return APP_REDRAW_PAGE;
    }
    if (s_scan_pending || s_clear_confirm) return APP_REDRAW_NONE;
    // AJie：按键先关选词卡片；键盘页 KEY1/KEY2 取消；搜索结果 KEY2 回正文，KEY1/KEY3 翻屏。
    // AJie: keys close the selection card first; on the keyboard KEY1/KEY2 cancel; on results KEY2 returns, KEY1/KEY3 page.
    if (s_view == READING && s_sel) { sel_close(); return sel_paint(ctx, MODE_GL16); }
    if (s_view == INPUT) {
        if (key != UI_KEY_1 && key != UI_KEY_2) return APP_REDRAW_NONE;
        s_view = s_input_parent == FIND ? FIND : READING;
        if (s_view == READING) sel_close();
        invalidate_prep();
        return APP_REDRAW_PAGE;
    }
    if (s_view == FIND && key == UI_KEY_2) { ajie_find_cancel(); s_view = READING; invalidate_prep(); return APP_REDRAW_PAGE; }
    if (s_view == READING && s_end_card && s_end_sync) {
        // 同步冲突卡：KEY1 留在这里，KEY3（或 KEY2）跳转。/ Sync card: KEY1 stay, KEY3 (or KEY2) jump.
        if (key == UI_KEY_1) { s_end_card = s_end_sync = false; return APP_REDRAW_PAGE; }
        if (key == UI_KEY_2 || key == UI_KEY_3) return sync_jump(ctx);
        return APP_REDRAW_NONE;
    }
    if (s_view == READING && s_end_card) {
        // 读完卡片：KEY1 留在这里，KEY2 回书架，KEY3 下一本。/ End card: KEY1 stay, KEY2 shelf, KEY3 next book.
        if (key == UI_KEY_1) { s_end_card = false; return APP_REDRAW_PAGE; }
        if (key == UI_KEY_2) return leave_book(ctx);
        if (key == UI_KEY_3 && s_next_path[0]) return open_next(ctx);
        return APP_REDRAW_NONE;
    }
    if (s_view == READING && s_sheet) {
        if (key == UI_KEY_1 || key == UI_KEY_2) { s_sheet = false; invalidate_prep(); return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (s_view == MANAGE) {
        if (key == UI_KEY_1) { s_view = SHELF; return APP_REDRAW_PAGE; }
        return APP_REDRAW_NONE;
    }
    if (s_view == SEARCH) { if (key == UI_KEY_1) { search_finish(ctx, false); return APP_REDRAW_PAGE; } return APP_REDRAW_NONE; }
    if (s_batch_confirm) { if (key == UI_KEY_1) { s_batch_confirm = false; return APP_REDRAW_PAGE; } return APP_REDRAW_NONE; }
    if (key == UI_KEY_2) {
        if (s_view == BULK) s_view = SHELF;
        else if (s_view == READING) {
            s_toolbar = !s_toolbar;
            s_key2_toggled = true;
            invalidate_prep();
        } else if (IS_LIST(s_view) && s_text) {
            s_view = READING;
            s_toolbar = false;
        } else {
            ctx->request_menu = true;
            return APP_REDRAW_NONE;
        }
        return APP_REDRAW_PAGE;
    }
    if (key != UI_KEY_1 && key != UI_KEY_3) return APP_REDRAW_NONE;
    int dir = key == UI_KEY_1 ? -1 : 1;
    if (s_view == READING) return turn_page(ctx, dir);
    int next = ctx->leaf + dir;
    if (next < 0 || next >= leaves()) return APP_REDRAW_NONE;
    ctx->leaf = next;
    return APP_REDRAW_PAGE;
}
static app_redraw_t on_key_long(app_ctx_t* ctx, int key) {
    if (key != UI_KEY_2) return APP_REDRAW_NONE;
    if (app_book_touch_locked()) {
        // 长按中键解锁。/ Hold the middle key to unlock.
        s_touch_lock = false;
        invalidate_prep();
        set_toast(ctx, "已解锁触摸");
        return s_comic ? comic_paint(ctx) : paint_reading(ctx, MODE_GL16);
    }
    if (s_comic && s_view == READING) return APP_REDRAW_NONE;
    if (s_view == READING && s_text) {
        // 阅读中长按中键：还原按下时切的工具栏，再加/删书签。/ While reading: undo the press's toolbar toggle, then toggle the bookmark.
        if (!s_key2_toggled || s_image_open) return APP_REDRAW_NONE;
        s_key2_toggled = false;
        s_toolbar = !s_toolbar;
        invalidate_prep();
        app_redraw_t r = toggle_bookmark(ctx);
        return r == APP_REDRAW_NONE ? APP_REDRAW_PAGE : r;
    }
    save_progress();
    ctx->request_menu = true;
    return APP_REDRAW_NONE;
}
// 跳到同步冲突卡里记下的位置。/ Jump to the position recorded for the sync-conflict card.
static app_redraw_t sync_jump(app_ctx_t* ctx) {
    s_end_card = s_end_sync = false;
    save_progress();
    if (!load_chapter(ctx, s_sync_ch, 0, false)) return APP_REDRAW_PAGE;
    s_page = book_layout_page_for_offset((uint64_t)s_text_len * s_sync_permille / 1000);
    save_progress();
    char msg[80];
    snprintf(msg, sizeof(msg), "已跳到 %.24s 的进度 %d%%", s_sync_dev[0] ? s_sync_dev : "其他设备", s_sync_pct);
    set_toast(ctx, msg);
    return APP_REDRAW_PAGE;
}
// 同步：“最新位置赢”。远端记录不是本机写的，说明别的设备在本机最后一次上传之后又读过；本机还有没传出去的进度（离线）就算本机更新。
// 设置里可选：询问（默认，弹卡片）/ 自动跳转（只在远端更靠后时自动，更靠前仍然询问）/ 忽略。
// Sync, "newest position wins": a remote record not written by this device means another device read after this device's
// last upload; progress still queued locally (offline) counts as newer here. The setting picks: ask (default, a card),
// jump automatically (only when the remote is further along; an earlier remote still asks) or ignore.
static bool apply_remote_progress(app_ctx_t* ctx) {
    aj_kosync_remote_t r;
    if (!s_text || !s_path[0] || !ajie_kosync_take_remote(s_path, &r) || r.ours) return false;
    const int mode = ajie_kosync_conflict_mode();
    if (mode == 2 || ajie_kosync_pending_count() > 0) return false;
    const int local = (int)percent(s_page);
    if (r.pct >= local - 1 && r.pct <= local + 1) return false;
    size_t ch = 0;
    uint16_t permille = 0;
    if (!ajie_kosync_locate(r.pct, &ch, &permille)) return false;
    s_sync_ch = ch;
    s_sync_permille = permille;
    s_sync_pct = r.pct;
    copy_text(s_sync_dev, sizeof(s_sync_dev), r.device[0] ? r.device : "其他设备");
    s_sync_when[0] = 0;
    if (r.timestamp > 1700000000) {
        const time_t t = (time_t)r.timestamp + (time_t)ajie_prefs_tz_offset_min() * 60;
        struct tm tmv;
        if (gmtime_r(&t, &tmv)) snprintf(s_sync_when, sizeof(s_sync_when), "%02d-%02d %02d:%02d", tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min);
    }
    if (mode == 1 && r.pct > local + 1) {
        save_progress();
        if (!load_chapter(ctx, ch, 0, false)) return false;
        s_page = book_layout_page_for_offset((uint64_t)s_text_len * permille / 1000);
        save_progress();
        char msg[80];
        snprintf(msg, sizeof(msg), "已同步到 %.24s 的进度 %d%%", s_sync_dev, r.pct);
        set_toast(ctx, msg);
        return true;
    }
    s_auto_step = 0;
    s_toolbar = s_sheet = false;
    s_end_card = true;
    s_end_sync = true;
    s_toast[0] = 0;
    invalidate_prep();
    return true;
}

// 先快后精的细化：停手后把同一页按灰阶重画，用一次 GL16 整屏推上去（黑白帧→抗锯齿灰阶，不闪）。
// The refinement: redraw the same page in gray once the reader rests and push it with one whole-screen GL16
// (binary frame to anti-aliased gray, no flash).
static app_redraw_t refine_page(app_ctx_t* ctx) {
    s_refine_armed = false;
    lock_draw();
    const bool ok = draw_reader_gray(ctx->fb, s_page);
    unlock_draw();
    if (!ok) return APP_REDRAW_NONE;
    sync_handle();
    s_area = k_all;
    s_area2.height = 0;
    s_reader_split = false;
    s_mode = MODE_GL16;
    s_area_wave = NULL;
    s_no_settle = true;
    s_present_label = "refine";
    s_refined = true;
    return APP_REDRAW_AREA;
}
static app_redraw_t on_tick(app_ctx_t* ctx) {
    if (ctx->consumed) return APP_REDRAW_NONE;
    // 进页直开失败：带原因回来源页。/ Direct open on entry failed: return to the origin with the reason.
    if (s_direct_failed) {
        s_direct_failed = false;
        ajie_toast_set(s_message[0] ? s_message : "这本书打不开");
        ctx->request_return = true;
        return APP_REDRAW_NONE;
    }
    // AJie 图片书：提示到时收起；停手半秒后预解码下一页。/ AJie picture books: hide an expired toast; predecode the next
    // page half a second after a turn.
    if (s_comic && s_view == READING) {
        const bool touching = ctx->touch && ctx->touch->touched;
        if (s_toast[0] && ctx->now_ms >= s_toast_until_ms && !touching) { s_toast[0] = 0; return comic_paint(ctx); }
        if (!touching && !s_comic_menu && ctx->now_ms - s_last_turn_ms >= 500) {
            lock_draw();
            bool did = aj_cm_idle();
            unlock_draw();
            if (did) ESP_LOGI(TAG, "comic predecoded next page");
        }
        return APP_REDRAW_NONE;
    }
    // AJie 重力转屏：每 250 ms 读一次加速度，方向稳定 1.2 秒才转。/ AJie gravity rotation: read every 250 ms, rotate once
    // the orientation holds for 1.2 s.
    if (aj_more_rot() == AJ_RM_ROT_AUTO && s_view == READING && s_text && ctx->sensor_ready &&
        !(ctx->touch && ctx->touch->touched) && ctx->now_ms - s_orient_ms >= 250) {
        s_orient_ms = ctx->now_ms;
        if (!s_sensor_on || !sc7a20h_powered(ctx->acc)) sensor_set(ctx, true);
        sc7a20h_sample_t sm;
        if (s_sensor_on && sc7a20h_read(ctx->acc, &sm) == ESP_OK &&
            aj_orient_feed(&s_orient, aj_orient_from_accel(sm.x_mg, sm.y_mg, sm.z_mg), ctx->now_ms, 1200) &&
            !s_toolbar && !s_sheet && !s_end_card && !s_sel && !s_image_open) {
            set_rot(ctx, s_orient.stable);
            return APP_REDRAW_FULL;
        }
    }
    // 长按后不松手拖动：扩选。/ Dragging after a long press: extend the selection.
    if (s_sel && s_sel_drag && s_view == READING && s_text) return sel_drag_tick(ctx);
    // 手指按着且可能在跟手翻页：这一轮只做跟手。/ A finger is down and may be following: this tick only follows.
    if (drag_track(ctx)) return APP_REDRAW_NONE;
    // 直开时没扫书架；万一落回书架（出错）再扫。/ Direct open skipped the shelf scan; scan if we land on the shelf (errors).
    if (s_view == SHELF && !s_text && !s_scan_pending && !s_shelf_scanned && !s_resume_path[0]) {
        scan_shelf(ctx);
        return APP_REDRAW_PAGE;
    }
    if (ajie_kosync_reader_tick() && apply_remote_progress(ctx)) { invalidate_prep(); return APP_REDRAW_PAGE; }
    if (s_save_failed && ctx->now_ms - s_save_retry_ms >= 15000) {
        s_save_retry_ms = ctx->now_ms;
        bool failed = s_save_failed;
        retry_progress();
        if (failed != s_save_failed) { invalidate_prep(); return APP_REDRAW_PAGE; }
    }
    if (s_scan_pending && ctx->now_ms - s_poll_ms >= 500) {
        s_poll_ms = ctx->now_ms;
        read_pico_sd_info_t info = {0};
        if (read_pico_sd_get_info(&info) == ESP_ERR_NOT_FINISHED) return APP_REDRAW_NONE;
        s_scan_pending = false;
        scan_shelf(ctx);
        if (s_direct_path[0]) {
            char path[BOOK_STORE_PATH_MAX];
            copy_text(path, sizeof(path), s_direct_path);
            s_direct_path[0] = 0;
            if (!open_book(ctx, path)) {
                // 打不开就把原因带回来源页显示，别悄悄退回去。/ Carry the reason back to the origin page instead of returning silently.
                ESP_LOGW(TAG, "direct open failed: %s", s_message);
                ajie_toast_set(s_message[0] ? s_message : "这本书打不开");
                ctx->request_return = true;
                return APP_REDRAW_NONE;
            }
            return APP_REDRAW_FULL;
        }
        if (s_resume_pending) {
            s_resume_pending = false;
            char path[BOOK_STORE_PATH_MAX];
            if (book_progress_last_path(path, sizeof(path))) {
                for (int i = 0; i < s_count; ++i) if (!s_shelf[i].removed && !strcmp(s_shelf[i].path, path)) {
                    copy_text(s_resume_path, sizeof(s_resume_path), path);
                    copy_text(s_resume_name, sizeof(s_resume_name), s_shelf[i].name);
                    break;
                }
            }
        }
        return APP_REDRAW_PAGE;
    }
    if (s_du_count && (s_du_count >= UI_SETTLE_DU_MAX ||
        ctx->now_ms - s_du_ms >= UI_SETTLE_IDLE_MS)) {
        s_area = s_du_area;
        s_mode = MODE_GL16;
        ESP_LOGI(TAG, "settle du=%u", s_du_count);
        return APP_REDRAW_AREA;
    }
    // AJie：卡片上待查的词、正在进行的全书搜索（一轮一章）。/ AJie: a word pending lookup, a running search (a chapter per tick).
    if (!(ctx->touch && ctx->touch->touched) && s_text) {
        if (s_view == READING && s_sel && !s_sel_drag && s_sel_dict == 1) return sel_lookup_tick(ctx);
        if (s_view == FIND && ajie_find_running()) return find_tick(ctx);
    }
    if (s_text && strcmp(s_font_path, ttf_font_path())) {
        size_t off = book_layout_page_start_offset(s_page);
        save_progress();
        lock_draw();
        invalidate_prep();
        bool ok = book_layout_build_blocks(s_text, s_text_len, s_blocks, s_block_count, body_rect(), s_px);
        if (ok) { s_page = book_layout_page_for_offset(off); s_layout_rect = body_rect(); }
        copy_text(s_font_path, sizeof(s_font_path), ttf_font_path());
        unlock_draw();
        if (!ok) { free_book(); s_view = SHELF; copy_text(s_message, sizeof(s_message), "字体重排失败，请重新打开图书"); }
        return APP_REDRAW_PAGE;
    }
    if (s_size_settle_ms && ctx->now_ms >= s_size_settle_ms) {
        s_size_settle_ms = 0;
        if (s_view == READING && !s_image_open) return paint_reading(ctx, MODE_GL16);
    }
    const bool touching = ctx->touch && ctx->touch->touched;
    // 提示条到时收起。/ Hide the toast when it expires.
    if (s_toast[0] && ctx->now_ms >= s_toast_until_ms && !touching) {
        s_toast[0] = 0;
        if (s_image_open) return APP_REDRAW_NONE;
        if (s_view == READING && s_text) {
            lock_draw(); draw_reader(ctx->fb, s_page, true); unlock_draw();
            s_area = aj_rx_toast_rect();
            s_mode = MODE_GL16;
            return APP_REDRAW_AREA;
        }
        if (IS_LIST(s_view)) return APP_REDRAW_PAGE;
    }
    const bool plain_reading = s_view == READING && s_text && !s_image_open && !s_toolbar && !s_sheet &&
                               !s_end_card && !s_clear_confirm && !s_sel && !touching;
    // 先快后精：停手约 0.9 秒、没有触摸、动画已结束后细化。/ Quick-then-refine: refine once the reader has rested ~0.9 s.
    if (s_refine_armed) {
        if (!plain_reading || !aj_rx_refresh_quick() || s_curl_on || s_drag.active) {
            if (!aj_rx_refresh_quick() || s_view != READING) s_refine_armed = false;
        } else if (ctx->now_ms - s_refine_ms >= REFINE_IDLE_MS && ctx->now_ms - s_last_turn_ms >= REFINE_IDLE_MS) {
            return refine_page(ctx);
        }
    }
    // 停下来半秒后预解码下一页的插图。/ Half a second after a turn, predecode the next page's images.
    // 解完再让预渲染线程把下一页整帧画好，翻页就直接用现成帧。/ Then let the preparation task draw the whole next
    // frame, so the turn uses a ready frame.
    if (plain_reading && ctx->now_ms - s_last_turn_ms >= 500 && predecode_next()) {
        if (kick_prep()) xSemaphoreTake(s_prep_done, portMAX_DELAY);
        return APP_REDRAW_NONE;
    }
    // 自动翻页：到点翻下一页；读完卡片出现时自动停。/ Auto turning: next page on schedule; the end card stops it.
    int ppm = aj_rx_auto_ppm(s_auto_step);
    if (ppm && plain_reading && ctx->now_ms - s_auto_last_ms >= 60000 / ppm) {
        s_auto_last_ms = ctx->now_ms;
        return turn_page_by(ctx, 1, false);
    }
    // 状态行显示时间时，分钟变了只刷页脚。/ With the clock shown, a new minute refreshes only the footer.
    if ((aj_rx_status_mask() & AJ_RX_ST_CLOCK) && plain_reading && ctx->now_ms - s_clock_check_ms >= 1000) {
        s_clock_check_ms = ctx->now_ms;
        int minute = clock_minute();
        if (minute >= 0 && minute != s_clock_min) {
            invalidate_prep();
            lock_draw(); draw_reader(ctx->fb, s_page, true); unlock_draw();
            s_area = progress_rect();
            s_mode = MODE_DU;
            return APP_REDRAW_AREA;
        }
    }
    // 后台排版线程在跑时，这里只兜底：当前页已经快要追上排版尽头（后台没跟上，或停在插图上）才同步排。
    // With the background layout task alive this is only a fallback: sync only when the reader is nearly at the end of the laid-out pages.
    if (s_view == READING && !s_image_open && s_text && !book_layout_complete() &&
        (!s_lay_task || s_page + 3 >= book_layout_page_count()) &&
        !s_toolbar && !(ctx->touch && ctx->touch->touched)) {
        const int64_t pt0 = esp_timer_get_time();
        lock_draw();
        const int64_t pt1 = esp_timer_get_time();
        invalidate_prep();
        bool ok = book_layout_extend(2);
        unlock_draw();
        ESP_LOGI(TAG, "reader time tick extend: lock wait %lld ms, layout %lld ms", (long long)((pt1 - pt0) / 1000),
                 (long long)((esp_timer_get_time() - pt1) / 1000));
        if (!ok) {
            free_book(); s_view = SHELF; ctx->leaf = 0;
            copy_text(s_message, sizeof(s_message), "排版失败：内存不足或章节过长");
            return APP_REDRAW_PAGE;
        }
        // 页数完成后随下次交互更新，避免阅读中重复刷屏。
        // Display the final page count on the next interaction, avoiding unsolicited refreshes.
    }
    if (s_shake_enabled && s_sensor_on && ctx->now_ms - s_sensor_ms >= 40) {
        s_sensor_ms = ctx->now_ms;
        if (!sc7a20h_powered(ctx->acc)) sensor_set(ctx, true);
        sc7a20h_events_t ev;
        if (sc7a20h_read_events(ctx->acc, &ev) == ESP_OK) {
            bool suppressed = s_view != READING || s_image_open || s_toolbar || s_clear_confirm || s_sel ||
                              (ctx->touch && ctx->touch->touched) || ctx->now_ms - s_last_turn_ms < 800;
            if (book_shake_feed(&s_shake, ev.aoi2_src & 0x40, suppressed, ctx->now_ms)) return turn_page_by(ctx, 1, false);
        }
    }
    return APP_REDRAW_NONE;
}
static EpdRect area_hint(app_ctx_t* ctx) { (void)ctx; return s_area; }

// AJie：阅读时电源键翻页。书打开、正文在屏上时电源键单击 = 下一页，双击 = 上一页；其余页面短按仍是锁屏。
// AJie: power-key page turns. With a book open on a text/comic page, one click = next, two = previous; other pages still lock.
static bool power_clicks_wanted(void) {
    return ajie_prefs_pwr_turn() && s_view == READING && (s_text || s_comic) && !s_image_open && !s_resume_path[0];
}
static app_redraw_t on_power_click(app_ctx_t* ctx, int dir) {
    if (s_comic) {
        if (s_comic_menu) { s_comic_menu = false; return comic_paint(ctx); }
        if (dir == -2) { (void)comic_turn(ctx, -1); return comic_turn(ctx, -1); }
        if (dir == 2) { (void)comic_turn(ctx, 1); return comic_turn(ctx, 1); }
        return comic_turn(ctx, dir);
    }
    if (s_toolbar) { s_toolbar = false; }
    // dir == -2：双击，先前已翻到下一页，这里一次退回两页。/ dir == -2: double click; the first click already went forward, step back two.
    if (dir == -2) { (void)turn_page(ctx, -1); return turn_page(ctx, -1); }
    // dir >= 2：刷新期间累积了多次按键，一次翻到位，只渲染最后一页。/ dir >= 2: several presses piled up during a refresh; jump in one go and render only the last page.
    if (dir >= 2) return turn_pages(ctx, 1, dir);
    return turn_page(ctx, dir);
}

const app_desc_t app_book = {
    .title = "图书 Books", .detail = "TF 卡 txt / epub 阅读", .enter_full = true, .owns_keys = true,
    .render = render, .present = present, .on_enter = on_enter, .on_exit = book_on_exit,
    .on_media_lost = book_on_media_lost,
    .on_gesture = gesture_event, .on_key = on_key, .on_key_long = on_key_long,
    .on_tick = on_tick, .area_hint = area_hint,
    .wants_power_clicks = power_clicks_wanted, .on_power_click = on_power_click,
};

// AJie 调试控制台用：一行阅读器状态（页码、章、总页、工具栏）。只读几个简单变量，不加锁，仅供调试输出。
// For the AJie debug console: one line of reader state. Reads a few plain variables without locking; debug output only.
void app_book_debug_state(char* out, size_t n) {
    if (!out || !n) return;
    if (s_view == READING && (s_text || s_comic)) {
        snprintf(out, n, "reader=1 rchapter=%u rpage=%u rtotal=%u toolbar=%d comic=%d path=\"%.80s\"", (unsigned)s_chapter,
                 (unsigned)s_page + 1, s_comic ? 0u : (unsigned)book_layout_page_count(), s_toolbar ? 1 : 0, s_comic ? 1 : 0, s_path);
    } else {
        snprintf(out, n, "reader=0 view=%d", (int)s_view);
    }
}

void app_book_open_direct(const char* path) {
    copy_text(s_direct_path, sizeof(s_direct_path), path ? path : "");
}
