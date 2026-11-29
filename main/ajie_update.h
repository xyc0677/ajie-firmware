/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 固件自动检查更新。设置/网页里配一个更新清单地址（默认空 = 不检查），联网时每天最多查一次；
 * 清单（tools/ajie-update-manifest.example.json）给出版本号、最低兼容版本、更新说明、app 与 assets 的下载地址
 * 和 sha256。有新版本时首页横幅提示；用户在“固件更新”页确认后，设备自己下载 app 写进另一 OTA 槽、需要时下载
 * assets 写进资源分区（与网页 OTA 同一套 ajie_assets_write_*），全部 sha256 校验通过才切换启动分区并重启；
 * 新固件起来后仍走 OTA 健康判定，坏了由 bootloader 回滚。
 *
 * AJie automatic firmware update check. A manifest URL is set in settings or on the web page (empty by default =
 * no checks); while online it is fetched at most once a day. The manifest
 * (tools/ajie-update-manifest.example.json) gives the version, the minimum compatible version, release notes, and
 * download URLs plus sha256 for the app and the assets. A newer version shows a home banner; after the user confirms
 * on the "Firmware update" page the device downloads the app into the other OTA slot and, when needed, the assets
 * into the assets partition (the same ajie_assets_write_* as the web OTA). Only when every sha256 matches does it
 * switch the boot partition and restart; the new firmware still goes through the OTA health check and the
 * bootloader rolls it back if it fails.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "ajie_update_src.h"
#include "cJSON.h"
#include "esp_err.h"

/// 出厂默认清单地址（设置里可改，保存成空串 = 不检查）。/ Factory-default manifest URL (changeable in settings; a saved empty string = no checks).
#define AJ_UPDATE_DEFAULT_URL "https://veradroid.wenjin.jp/static/ajie/update.json"

/// 备用清单地址：只在使用默认地址、官网取不到时依次尝试（国内常因 Cloudflare 不稳而失败）。用户自己填的地址不加备用。
/// Fallback manifest URLs: tried in order only while the default URL is in use and the main site cannot be reached
/// (often the case from mainland China, where Cloudflare is flaky). A user-entered URL gets no fallbacks.
#define AJ_UPDATE_MIRROR_MANIFEST_1 "https://cdn.jsdmirror.com/gh/xyc0677/ajie-firmware-dist@main/update.json"
#define AJ_UPDATE_MIRROR_MANIFEST_2 "https://gcore.jsdelivr.net/gh/xyc0677/ajie-firmware-dist@main/update.json"

typedef enum {
    AJ_UPD_IDLE = 0,
    AJ_UPD_CHECKING,      ///< 正在取清单 / Fetching the manifest
    AJ_UPD_LATEST,        ///< 已是最新 / Up to date
    AJ_UPD_AVAILABLE,     ///< 有新版本，可安装 / A newer version can be installed
    AJ_UPD_INCOMPATIBLE,  ///< 有新版本但当前版本太旧，不能在线升级 / Newer, but this version is too old to update online
    AJ_UPD_INSTALLING,    ///< 正在下载/写入 / Downloading and writing
    AJ_UPD_DONE,          ///< 写好了，即将重启 / Written; restarting
    AJ_UPD_FAILED,        ///< 失败，msg 是原因 / Failed; msg says why
} aj_upd_state_t;

typedef struct {
    aj_upd_state_t state;
    char version[24];      ///< 清单里的版本 / Manifest version
    char min_version[24];  ///< 最低兼容版本 / Minimum compatible version
    bool need_assets;      ///< 也要更新资源镜像 / The assets image must be updated too
    int phase;             ///< 1 程序，2 资源 / 1 app, 2 assets
    int pct;               ///< 当前阶段进度 / Progress of the current phase
    char msg[96];
} aj_upd_status_t;

/// 开机读配置。/ Load the configuration at boot.
void ajie_update_init(void);
/// 清单地址（空 = 不检查）。/ Manifest URL (empty = no checks).
const char* ajie_update_url(void);
/// 只接受空串或 http(s):// 开头、不超过 200 字节。/ Accepts "" or an http(s):// URL up to 200 bytes.
esp_err_t ajie_update_set_url(const char* url);
/// 知道有比当前新的版本（上次检查的结果，重启后仍记得）。/ A newer version is known (last check, kept across reboots).
bool ajie_update_available(char* version, size_t n);
/// 联网会话起来/结束时调用：起来时按“每天一次”检查；结束前等检查收尾。/ Session up/down: check once a day when up;
/// wait for a running check before going down.
void ajie_update_on_session(bool up);
/// 立即检查（必须已联网）；已在忙返回 false。/ Check now (must be online); false when busy.
bool ajie_update_check_async(void);
/// 开始下载安装（必须已联网且状态为 AVAILABLE）。/ Start download and install (online, state AVAILABLE).
bool ajie_update_install_async(void);
void ajie_update_status(aj_upd_status_t* out);
/// 更新说明（状态为 AVAILABLE/INCOMPATIBLE 时有效）。/ Release notes (valid in AVAILABLE/INCOMPATIBLE).
const char* ajie_update_notes(void);
/// 清单里 bootloader_changed 为 true：引导程序有变化，在线更新带不上，需网页安装重刷。/ The manifest says bootloader_changed: the online update cannot carry it, a web install is needed.
bool ajie_update_bootloader_changed(void);
bool ajie_update_busy(void);
/// 清单里的发布日期（可能为空）。/ Release date from the manifest (may be empty).
const char* ajie_update_date(void);
/// 跳过当前清单版本：首页横幅与设置不再提示它。/ Skip the manifest version: the banner and settings stop announcing it.
void ajie_update_skip(void);
bool ajie_update_is_skipped(void);
/// 下载程序阶段可取消（旧固件不动）。/ The app download phase can be cancelled (the old firmware stays).
bool ajie_update_can_cancel(void);
void ajie_update_cancel(void);

/// 网页设置项：清单地址、立即检查。/ Web settings: manifest URL and "check now".
void ajie_update_settings_items(cJSON* items);
esp_err_t ajie_update_settings_apply(cJSON* root);

/// 清单验签策略：true = 没有签名的清单一律拒绝；false（默认）= 无签名只警告（过渡期）。签名无效永远拒绝。
/// Signature policy: true rejects unsigned manifests; false (default) only warns (transition). An invalid signature is always rejected.
bool ajie_update_sig_required(void);
void ajie_update_set_sig_required(bool on);
