/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 双模式传书生命周期和跨任务状态；存储策略由调用方注入。
 * AP/STA transfer lifecycle and cross-task status; caller supplies storage policy.
 * 冻结：图书 TXT/EPUB；完整字体部署使用独立 TF 目录的 TTF；不依赖页面或图书实现。
 * Frozen: TXT/EPUB books and complete TTF fonts in a separate TF directory; no page or book implementation dependency.
 * 冻结：热点网页或停服后的设备触屏可配网；已有WiFi模式不接受远程修改凭据。
 * Frozen: AP webpage or stopped-service device UI may provision; STA rejects remote credential changes.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "read_pico_transfer_network.h"

#define READ_PICO_TRANSFER_PASSWORD "readpico"
#define READ_PICO_TRANSFER_URL "http://192.168.4.1"

typedef enum {
    READ_PICO_TRANSFER_MODE_AP = 0, ///< 设备热点 / Device hotspot
    READ_PICO_TRANSFER_MODE_STA, ///< 已有 WiFi / Existing WiFi
} read_pico_transfer_mode_t;

typedef enum {
    READ_PICO_TRANSFER_STOPPED, ///< 已停止 / Stopped
    READ_PICO_TRANSFER_STARTING, ///< 启动中 / Starting
    READ_PICO_TRANSFER_READY, ///< 等待上传 / Ready
    READ_PICO_TRANSFER_UPLOADING, ///< 接收中 / Receiving
    READ_PICO_TRANSFER_ERROR, ///< 网络或请求失败 / Network or request failed
} read_pico_transfer_state_t;

typedef struct {
    read_pico_transfer_mode_t mode; ///< 网络模式，默认热点 / Network mode, default AP
    const char *root_dir; ///< 已挂载根目录，start 内复制 / Mounted root, copied by start
    const char *font_dir; ///< 可选 TF 字体目录；调用方须暂停 SD 字体读取至 stop 返回 / Optional TF font directory; caller must suspend SD font reads until stop returns
    bool is_flash; ///< 内置存储标志 / Internal storage flag
    size_t file_limit; ///< 单文件上限，零表示不限 / Per-file limit, zero means unlimited
    uint64_t (*free_bytes_cb)(void *ctx); ///< 查询可用字节 / Query available bytes
    void *free_bytes_ctx; ///< 回调上下文，stop 前有效 / Callback context valid until stop
    esp_err_t (*file_changed_cb)(const char *path); ///< 文件提交、改名或删除后清除进度；失败不回滚文件 / Clear progress after commit, rename or deletion; failure never rolls back the file
    const char *screensaver_dir; ///< 可选屏保图片目录；空且根在 /sdcard/ 下时用 /sdcard/screensaver，内置存储禁用 / Optional screensaver directory; NULL with a /sdcard/ root means /sdcard/screensaver, disabled on flash
    /// AJie：设备设置与统计回调，可为 NULL。在 HTTP 任务里调用，实现方负责线程安全。
    /// AJie: device settings and stats hooks, may be NULL. Called from the HTTP task; the implementation is thread-safe.
    const struct read_pico_transfer_hooks_s *hooks;
    /// AJie：只连 Wi-Fi 不开网页服务（阅读时后台同步用，书文件不会被网页改动）。/ AJie: Wi-Fi only, no web server (background sync while reading).
    bool no_http;
} read_pico_transfer_cfg_t;

/// AJie 设备回调。返回的字符串用 malloc 分配，由调用方 free。/ AJie device hooks. Returned strings are malloc'd; the caller frees.
typedef struct read_pico_transfer_hooks_s {
    /// 设置的 JSON：{"items":[{"key","label","group","type":"enum|bool|int","value","options":[{"value","label"}],"min","max","step"}]}。
    /// Settings JSON: {"items":[{"key","label","group","type":"enum|bool|int","value","options":[...],"min","max","step"}]}.
    char *(*settings_get)(void *ctx);
    /// 应用一组修改 {"key":value,...}；未知键忽略，越界返回 ESP_ERR_INVALID_ARG。
    /// Apply changes {"key":value,...}; unknown keys are ignored, out-of-range values return ESP_ERR_INVALID_ARG.
    esp_err_t (*settings_set)(const char *json, void *ctx);
    /// 阅读统计 JSON：{"dated","today","week","month","total","pages","finished","streak","best","days":[最近 371 天的分钟，[0] 是今天]}。
    /// Stats JSON: {"dated","today","week","month","total","pages","finished","streak","best","days":[minutes for the last 371 days, [0] = today]}.
    char *(*stats_get)(void *ctx);
    /// 倒数日列表 JSON：{"items":[{"name","date":"YYYY-MM-DD","lunar":bool,"yearly":bool}]}，最多 12 项。
    /// Countdown list JSON: {"items":[{"name","date":"YYYY-MM-DD","lunar":bool,"yearly":bool}]}, at most 12.
    char *(*countdown_get)(void *ctx);
    /// 用整个列表替换（同上格式）；格式错返回 ESP_ERR_INVALID_ARG。/ Replace the whole list (same shape).
    esp_err_t (*countdown_set)(const char *json, void *ctx);
    void *ctx;
    /// AJie 扩展数据（/ajie?k=名字）：name 只含 [a-z0-9_]，最长 24。get 返回 malloc 的 JSON 对象字符串，NULL 为 404；
    /// set 收到 JSON 正文（最多 TRANSFER_EXT_BODY_MAX 字节，在 PSRAM），ESP_ERR_NOT_FOUND 为未知名字。
    /// AJie extension data (/ajie?k=name): name is [a-z0-9_], up to 24. get returns a malloc'd JSON object string
    /// (NULL = 404); set receives a JSON body (up to TRANSFER_EXT_BODY_MAX bytes, in PSRAM); NOT_FOUND = unknown name.
    char *(*ext_get)(const char *name, void *ctx);
    esp_err_t (*ext_set)(const char *name, const char *json, size_t len, void *ctx);
    /// AJie：多本书的 ZIP 压缩包导入：把 zip_path 里支持的图书逐个解到 dest_dir，返回导入本数（≥0）或负数错误；report 写一句人话。
    /// 在 HTTP 任务里调用，可能耗时几十秒；可为 NULL（此时 .zip 上传被拒）。
    /// AJie: import a multi-book ZIP: extract each supported book from zip_path into dest_dir; returns the number imported (>=0)
    /// or a negative error; report gets a human sentence. Called from the HTTP task and may take tens of seconds; NULL rejects .zip uploads.
    int (*book_import_zip)(const char *zip_path, const char *dest_dir, char *report, size_t report_cap, void *ctx);
    /// AJie：一本书上传完成后调用（可选）。返回 true 表示按书名改过名，new_name 是新的文件名（不含目录）。可为 NULL。
    /// AJie: called after a book upload (optional). True means it was renamed from its metadata; new_name is the new base name.
    bool (*book_post_upload)(const char *path, char *new_name, size_t cap, void *ctx);
} read_pico_transfer_hooks_t;

typedef struct {
    read_pico_transfer_state_t state; ///< 当前状态 / Current state
    read_pico_transfer_mode_t mode; ///< 网络模式 / Network mode
    char url[64]; ///< 可访问地址，未联网为空 / Reachable address, empty when offline
    char wifi_ssid[33]; ///< 已保存网络名称，不含密码 / Saved network name, never a password
    bool wifi_configured; ///< 存在有效凭据 / Valid credentials saved
    bool network_ready; ///< 已取得可用网络地址 / Usable network address acquired
    unsigned sta_count; ///< 连接数 / Station count
    char ssid[33]; ///< 热点名称 / AP name
    char cur_name[121]; ///< 完整 UTF-8 文件名 / Complete UTF-8 filename
    size_t cur_bytes; ///< 已接收字节 / Received bytes
    size_t cur_total; ///< 本次总字节 / Request total bytes
    unsigned done_count; ///< 成功提交数 / Successfully committed files
    unsigned changed_count; ///< 提交、删除或进度清理重试成功的次数 / Commits, deletions, or successful progress-cleanup retries
    esp_err_t last_error; ///< 最近错误 / Last error
    /// AJie：本次服务的 4 位升级码，网页上传固件/资源镜像前必须输入（设备屏上显示，防同一局域网他人刷机）。
    /// AJie: this service's 4-digit update code; the web page must send it before a firmware/assets upload (shown
    /// on the device screen, so others on the LAN cannot flash the device).
    char ota_code[8];
} read_pico_transfer_status_t;

/// 同一控制任务串行启动/停止；重复启动返回状态错误。/ Serialize start/stop on one owner task; repeated start fails.
esp_err_t read_pico_transfer_start(const read_pico_transfer_cfg_t *cfg);
/// 等待请求退出并释放本组件资源；可重复调用。/ Join requests and release owned resources; repeatable.
void read_pico_transfer_stop(void);
/// 原子拒绝文件操作期间的停止；成功则已停服，由同一控制任务调用。/ Atomically refuse stopping during file operations; true means stopped. Owner task only.
bool read_pico_transfer_try_stop_if_idle(void);
/// 跨任务复制一致状态快照。/ Copy a consistent snapshot across tasks.
void read_pico_transfer_get_status(read_pico_transfer_status_t *out);
/// 控制任务每500ms驱动有界连接重试与15秒超时。/ Owner task polls every 500 ms for bounded retries and a 15 s timeout.
void read_pico_transfer_service_poll(void);
/// 只读已保存SSID；未配置仍返回ESP_OK。/ Read only the saved SSID; unconfigured still returns ESP_OK.
esp_err_t read_pico_transfer_get_saved_wifi(char ssid[33], bool *configured);
/// 仅热点或停止状态可遗忘；上传中拒绝。/ Forget only while AP or stopped; rejected during upload.
esp_err_t read_pico_transfer_forget_wifi(void);
/// 停服后同步扫描2.4GHz网络；最多16个去重SSID，按信号降序，所有临时资源均释放。/ Scan synchronously while stopped; up to 16 unique SSIDs by descending RSSI; release all temporary resources.
esp_err_t read_pico_transfer_scan_wifi(read_pico_transfer_network_t out[READ_PICO_TRANSFER_SCAN_MAX], size_t *count);
/// 停服后保存设备输入的凭据，不自动连接；密码校验与网页相同。/ Save device-entered credentials while stopped without connecting; validation matches the webpage.
esp_err_t read_pico_transfer_save_wifi(const char *ssid, const char *password);
