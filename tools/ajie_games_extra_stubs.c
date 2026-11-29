/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * 主机游戏测试用的桩：ajie_prefs.c 把图片设置同步给 book_image，主机上不链接图片解码，这里给空实现。
 * Stubs for the host game tests: ajie_prefs.c pushes the image settings to book_image; the host does not link the
 * decoder, so these are no-ops.
 */
#include <stdbool.h>

void book_image_set_autolevel(bool on) { (void)on; }

// 设置命名空间迁移与 NVS 护栏：主机测试里不需要，给空桩让链接通过。
// NVS schema migration and guard hooks: not needed in this host test; empty stubs so it links.
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t nvs_handle_t;
typedef void (*ajie_nvs_migrate_fn)(nvs_handle_t, int, int);
int ajie_nvs_schema_run(nvs_handle_t h, int current, ajie_nvs_migrate_fn fn, bool existing) { (void)h; (void)fn; (void)existing; return current; }
void ajie_rel_nvs_guard(void) {}
int ajie_rel_nvs_cleanup(void) { return 0; }
