/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 书源：OPDS 目录（Atom，如 calibre-web）和 WebDAV（PROPFIND）。列目录、下载 EPUB/TXT 到书架、
 * 把阅读统计和进度备份到 WebDAV。只做够用的 XML 扫描，不引入解析库。阻塞调用，只能在工作任务里用。
 * 浏览方式参考 CrossMux src/activities/browser/OpdsBookBrowserActivity（MIT）；OPDS 搜索（OpenSearch
 * 模板）和分页参考 KOReader 的 OPDS 浏览器（plugins/opds.koplugin）思路，断点续传用 HTTP Range，代码为自写。
 *
 * AJie book sources: OPDS catalogs (Atom, e.g. calibre-web) and WebDAV (PROPFIND). List folders,
 * download EPUB/TXT into the shelf and back reading stats and progress up to WebDAV. A minimal XML
 * scanner, no parser library. Blocking: worker tasks only. Browsing follows CrossMux
 * src/activities/browser/OpdsBookBrowserActivity (MIT); OPDS search (OpenSearch templates) and paging
 * follow the ideas of KOReader's OPDS browser (plugins/opds.koplugin); resumable downloads use HTTP Range.
 * The code is written here.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ajie_sync_cfg.h"
#include "esp_err.h"

#define AJ_FEED_TITLE_MAX 96
#define AJ_FEED_HREF_MAX 384
#define AJ_FEED_MAX 120

typedef enum { AJ_FEED_FOLDER = 0, AJ_FEED_EPUB, AJ_FEED_TXT, AJ_FEED_IMAGE } aj_feed_kind_t;

typedef struct {
    char title[AJ_FEED_TITLE_MAX];
    char author[48];
    char href[AJ_FEED_HREF_MAX];  ///< 绝对地址 / Absolute URL
    uint32_t size;
    uint8_t kind;
} aj_feed_item_t;

typedef struct {
    aj_feed_item_t* items;   ///< PSRAM，AJ_FEED_MAX 项 / PSRAM, AJ_FEED_MAX entries
    int count;
    char title[AJ_FEED_TITLE_MAX];
    char next[AJ_FEED_HREF_MAX];  ///< OPDS 下一页，没有为空 / OPDS next page or empty
    /// OPDS 搜索链接：OpenSearch 描述地址或带 {searchTerms} 的模板，没有为空。
    /// OPDS search link: an OpenSearch description URL or a {searchTerms} template; empty when absent.
    char search[AJ_FEED_HREF_MAX];
} aj_feed_t;

/// 列目录：OPDS 解析 Atom，WebDAV 发 PROPFIND Depth:1。url 为空用配置里的地址。
/// List a folder: Atom for OPDS, PROPFIND Depth:1 for WebDAV. An empty url means the configured address.
/// ESP_ERR_INVALID_STATE = 认证失败；ESP_ERR_NOT_SUPPORTED = 未配置。/ INVALID_STATE = auth failed; NOT_SUPPORTED = unset.
esp_err_t ajie_feed_list(aj_src_t src, const char* url, aj_feed_t* out);

/// AJie 相框：列 WebDAV 目录，只要文件夹和 JPG/PNG（kind = AJ_FEED_IMAGE），不列书。
/// AJie photo frame: list a WebDAV folder with folders and JPG/PNG only (kind = AJ_FEED_IMAGE), no books.
esp_err_t ajie_feed_list_images(const char* url, aj_feed_t* out);

/// OPDS 搜索：link 是目录里的 search 链接（见 aj_feed_t.search），terms 为搜索词。需要时先取 OpenSearch
/// 描述找 Atom 模板，再展开 {searchTerms} 等参数并列出结果；展开后的地址写进 url_out（可为 NULL）。
/// OPDS search: link is the catalog's search link (see aj_feed_t.search) and terms the query. Fetches the
/// OpenSearch description for an Atom template when needed, expands {searchTerms} and friends and lists the
/// results; the expanded URL goes to url_out (may be NULL). ESP_ERR_NOT_FOUND = no usable template.
esp_err_t ajie_feed_search(aj_src_t src, const char* link, const char* terms, aj_feed_t* out, char* url_out, size_t cap);

typedef void (*aj_feed_progress_t)(size_t done, size_t total, void* user);
/// 下载一本书到上传书根，out_path 回填。文件先写 .part 再改名；网络中断时保留 .part，下次同名下载用
/// Range 续传。/ Download into the upload root (.part, then rename). A dropped connection keeps the .part
/// and the next download of the same book resumes it with a Range request.
/// ESP_ERR_INVALID_SIZE = 放不下；ESP_ERR_INVALID_STATE = 已取消或认证失败。
esp_err_t ajie_feed_download(aj_src_t src, const aj_feed_item_t* item, char* out_path, size_t cap,
                             aj_feed_progress_t cb, void* user, volatile bool* cancel);

/// 把阅读统计（stats.json）和每本书的进度（progress.json）传到 WebDAV 备份目录。
/// Upload reading stats (stats.json) and per-book progress (progress.json) to the WebDAV backup folder.
esp_err_t ajie_dav_backup(int* books);
