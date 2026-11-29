/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 微信读书笔记转 Markdown（纯 C + cJSON，主机可测）。输入是网页接口的原始 JSON：
 *   /web/book/bookmarklist?bookId=  → {"updated":[{chapterUid,markText,range,createTime}],"chapters":[{chapterUid,title}]}
 *   /web/review/list?bookId=&listType=11&mine=1&synckey=0 → {"reviews":[{"review":{chapterUid,abstract,content,range,type}}]}
 * 字段参考开源导出工具（obsidian-weread-plugin 的接口文档、weread2notion，均只看接口），代码为自写。
 * 按章节顺序、章内按位置排列；想法和对应划线（同一 range）合在一起，书评放最后。
 *
 * WeRead notes to Markdown (plain C + cJSON, host-testable). Inputs are the raw web API JSON shown above.
 * Field names follow open-source exporters (the obsidian-weread-plugin API notes and weread2notion, interfaces
 * only); the code is new. Ordered by chapter and position; a thought is merged with the highlight sharing its
 * range; book reviews go last.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/// 返回条目数（划线 + 想法），JSON 不对返回 -1。*out 由 malloc 分配，调用方 free。
/// Returns the entry count (highlights + thoughts), -1 on bad JSON. *out is malloc'd; the caller frees.
int wrn_format_markdown(const char* title, const char* author, const char* bookmarks_json, const char* reviews_json,
                        char** out);

#ifdef __cplusplus
}
#endif
