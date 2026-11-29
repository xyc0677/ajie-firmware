/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: MIT
 *
 * 微信读书网页接口客户端（AJie）。协议与解码移植自 CrossMux lib/WeReadWebApi（MIT）。
 * 所有函数都是阻塞调用，只能在工作任务里用，不能在主循环里直接调。Wi-Fi 由调用方先连好。
 *
 * WeRead web API client for AJie. Protocol and decoding are ported from CrossMux
 * lib/WeReadWebApi (MIT). Every call blocks: use a worker task, never the main loop.
 * The caller brings Wi-Fi up first.
 *
 * 冻结：非官方接口。只在用户主动操作时联网；默认不下载整本，整本缓存由用户点按触发。
 * Frozen: Unofficial API. Network only on explicit user action; whole-book caching only on user request.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WEREAD_ID_MAX 32
#define WEREAD_TITLE_MAX 128
#define WEREAD_AUTHOR_MAX 64
#define WEREAD_URL_MAX 320

typedef struct {
    char book_id[WEREAD_ID_MAX];
    char title[WEREAD_TITLE_MAX];
    char author[WEREAD_AUTHOR_MAX];
    char cover_url[WEREAD_URL_MAX];
    int progress_pct;     ///< 云端进度 0..100，未知为 -1 / Cloud progress 0..100, -1 if unknown
    uint32_t read_time;   ///< 最近阅读时间（unix 秒），用于排序 / Last read time (unix seconds) for sorting
    bool finished;
    bool is_txt;          ///< 网文类（t_0/t_1 正文）/ Web-novel style (t_0/t_1 content)
} weread_book_t;

typedef enum {
    WEREAD_LOGIN_WAITING = 0,  ///< 等手机扫码 / Waiting for the phone to scan
    WEREAD_LOGIN_SCANNED,      ///< 已扫码，等手机上确认 / Scanned, waiting for confirmation
    WEREAD_LOGIN_OK,           ///< 登录成功，凭据已存 NVS / Logged in, credentials saved to NVS
    WEREAD_LOGIN_EXPIRED,      ///< 二维码过期，需要重新开始 / QR expired; start again
    WEREAD_LOGIN_ERROR,        ///< 网络或协议错误 / Network or protocol error
} weread_login_state_t;

/// 读 NVS 里的凭据（wr_vid / wr_skey / wr_rt / wr_fp）。开机或进页时调用一次，不联网。
/// Load credentials (wr_vid / wr_skey / wr_rt / wr_fp) from NVS. Call once; no network.
esp_err_t weread_init(void);
bool weread_logged_in(void);
/// 登录用户昵称，没有则空串。/ Logged-in user's nickname, or an empty string.
const char* weread_user_name(void);
/// 清掉本机凭据。/ Forget local credentials.
void weread_logout(void);

/// 开始扫码登录：拿 uid，输出要做成二维码的网址。/ Begin QR login: get a uid and output the URL to encode.
esp_err_t weread_login_begin(char* qr_url, size_t cap);
/// 轮询一次登录状态（最多阻塞 timeout_ms）。成功时保存凭据。
/// Poll the login state once (blocks up to timeout_ms). Saves credentials on success.
weread_login_state_t weread_login_poll(int timeout_ms);

/// 用 wr_rt 续期 wr_skey。会话开始时先调。/ Renew wr_skey with wr_rt. Call at the start of a session.
esp_err_t weread_renew(void);

/// 拉书架，按最近阅读排序。/ Fetch the shelf, sorted by recent reading.
esp_err_t weread_shelf(weread_book_t* out, int cap, int* count);
/// 下载封面图片字节（JPEG/PNG，调用方 free）。/ Download cover bytes (JPEG/PNG; caller frees).
esp_err_t weread_download(const char* url, uint8_t** data, size_t* len, size_t limit);

typedef void (*weread_progress_cb_t)(int done, int total, void* user);
/// 把整本（有权阅读的章节）缓存成 EPUB，写到 out_dir/<书名>.epub，路径回填到 out_path。
/// 每章回调一次进度（重试状态变化时也回调）；*cancel 置真则尽快停止。没有权限的章节跳过。
/// 断点续传：每章下好就存到 <挂载点>/.ajie/wrdl/<bookId>/，失败或取消都保留，再调用时跳过已下的章节；
/// 打包成功后删除。网络/服务器错误每章重试 3 次（退避 1/2/4 秒）。失败原因见 weread_cache_status()。
/// Cache the whole book (chapters the account may read) as EPUB at out_dir/<title>.epub; the path
/// goes to out_path. Calls back per chapter (and when the retry state changes); a true *cancel stops soon.
/// Chapters without access are skipped. Resumable: each chapter is stored under <mount>/.ajie/wrdl/<bookId>/
/// as soon as it arrives, kept on failure or cancel and reused by the next call, removed after packaging.
/// Network/server errors are retried 3 times per chapter (1/2/4 s backoff). See weread_cache_status() for why it failed.
esp_err_t weread_cache_book(const weread_book_t* book, const char* out_dir, char* out_path, size_t cap,
                            weread_progress_cb_t cb, void* user, volatile bool* cancel);

/// 整本缓存的结果分类（给界面显示具体原因）。/ Outcome class of a whole-book cache (for a specific UI reason).
typedef enum {
    WEREAD_DL_OK = 0,
    WEREAD_DL_CANCELLED,  ///< 用户取消或离页；已下章节保留 / cancelled or page left; fetched chapters kept
    WEREAD_DL_NETWORK,    ///< 网络超时/断开，重试用尽 / network timeout or drop after retries
    WEREAD_DL_AUTH,       ///< 登录过期且续期失败，需重新扫码 / session expired and renewal failed: scan again
    WEREAD_DL_CLOCK,      ///< 系统时间未同步 / clock not synced
    WEREAD_DL_HTTP,       ///< 服务器拒绝（http_status）/ server refused (http_status)
    WEREAD_DL_PROTOCOL,   ///< 返回内容不认识 / unexpected response
    WEREAD_DL_NO_SPACE,   ///< 存储空间不足 / storage full
    WEREAD_DL_STORAGE,    ///< 写存储失败 / storage write failed
    WEREAD_DL_NO_MEMORY,  ///< 内存不足 / out of memory
    WEREAD_DL_NOTHING,    ///< 没有可读章节 / no readable chapter
} weread_dl_reason_t;

/// 最近一次（或正在进行的）整本缓存状态。/ State of the last (or running) whole-book cache.
typedef struct {
    weread_dl_reason_t reason;
    int chapter;      ///< 出错的章节（从 1 起，0 表示目录或整体）/ failing chapter (1-based; 0 = TOC or overall)
    int total;        ///< 章节总数 / chapter count
    int http_status;  ///< 最后一次 HTTP 状态码，没有为 0 / last HTTP status, 0 if none
    esp_err_t err;    ///< 底层错误码 / underlying error code
    int cached;       ///< 本次开始前已缓存可复用的章节数 / chapters reused from an earlier run
    int skipped;      ///< 无权限跳过的章节数 / chapters skipped for lack of access
    int retry;        ///< 正在第几次重试，0 表示没有 / current retry number, 0 if none
    bool offline;     ///< 正在等 Wi-Fi 重连 / waiting for Wi-Fi to come back
} weread_dl_status_t;

/// 复制整本缓存状态（不加锁，下载中也可随时读）。/ Copy the cache status (lock-free; safe during a download).
void weread_cache_status(weread_dl_status_t* out);
/// 断点续传：已缓存在本机、下次可直接复用的章节数（没有为 0）。不联网，不等下载锁。
/// Resume support: number of chapters already cached locally for this book (0 if none). No network, no lock.
int weread_cache_partial(const char* book_id, const char* out_dir);

/// 读云端进度：章节序号（从 0 起，与缓存 EPUB 的章节顺序一致）和百分比。
/// Read cloud progress: chapter index (0-based, matching the cached EPUB order) and percent.
esp_err_t weread_get_progress(const char* book_id, int* chapter_index, int* pct);
/// 上报进度。/ Upload progress.
esp_err_t weread_push_progress(const char* book_id, int chapter_index, int pct);

/// AJie 笔记同步：带登录态 GET 一个网页 JSON 接口（path 以 / 开头，如 "/web/book/bookmarklist?bookId=…"），
/// 会话失效时续期一次。*json 为紧凑 JSON 文本（PSRAM，调用方 free）。错误码同上。
/// AJie notes sync: authenticated GET of a web JSON endpoint (path starts with /, e.g. "/web/book/bookmarklist?bookId=…"),
/// renewing once on a dead session. *json is compact JSON text (PSRAM; caller frees). Error codes as above.
esp_err_t weread_api_get(const char* path, char** json);

#ifdef __cplusplus
}
#endif
