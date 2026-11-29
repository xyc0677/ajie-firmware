/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 设置键版本迁移，见 ajie_nvs_schema.h。/ AJie setting-key version migration, see ajie_nvs_schema.h.
 */
#include "ajie_nvs_schema.h"

#include "esp_log.h"

static const char* TAG = "ajie_schema";

int ajie_nvs_schema_run(nvs_handle_t h, int current, ajie_nvs_migrate_fn fn, bool existing) {
    uint8_t rec = 1;
    if (nvs_get_u8(h, AJ_SCHEMA_KEY, &rec) != ESP_OK || rec < 1) rec = 1;
    const int from = rec;
    if (from >= current) return from;
    for (int v = from; v < current; v++) {
        if (fn) fn(h, v, v + 1, existing);
        ESP_LOGI(TAG, "schema %d -> %d (%s)", v, v + 1, existing ? "existing" : "fresh");
    }
    nvs_set_u8(h, AJ_SCHEMA_KEY, (uint8_t)current);
    nvs_commit(h);
    return from;
}
