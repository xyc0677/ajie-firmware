/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 对时。见 ajie_time.h。/ AJie time sync. See ajie_time.h.
 */
#include "ajie_time.h"

#include "ajie_prefs.h"

#include <stdatomic.h>
#include <stdint.h>
#include <sys/time.h>

#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "read_pico_pmu.h"
#include "read_pico_pmu_protocol.h"

static const char* TAG = "ajie_time";
// 待写入 PMU 的 UTC 秒；0 表示没有。/ UTC seconds waiting for the PMU; 0 means none.
static _Atomic uint32_t s_pending;

static void on_sync(struct timeval* tv) {
    // PMU 接受 2000–2099 年。/ The PMU accepts years 2000–2099.
    if (tv->tv_sec >= 946684800 && tv->tv_sec <= 4102444799) atomic_store(&s_pending, (uint32_t)tv->tv_sec);
}

void ajie_time_start(void) {
    // 先用 PMU 里存的时间设系统时钟（深睡醒来系统时钟是零），微信读书签名要用。
    // Seed the system clock from the PMU RTC first (it is zero after deep sleep); WeRead signing needs it.
    if (read_pico_pmu_ready()) {
        read_pico_pmu_cmd(PMU_CMD_TIME_GET, NULL, 0);
        const pmu_snapshot_t* p = read_pico_pmu_get();
        if (p->time_ok && p->time_synced && p->unix_sec > 1700000000u) {
            struct timeval tv = { .tv_sec = (time_t)p->unix_sec };
            settimeofday(&tv, NULL);
        }
    }
    if (esp_netif_init() != ESP_OK) {
        ESP_LOGW(TAG, "netif init failed, no time sync");
        return;
    }
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "ntp.aliyun.com");
    esp_sntp_setservername(1, "pool.ntp.org");
    sntp_set_time_sync_notification_cb(on_sync);
    esp_sntp_init();
}

void ajie_time_poll(void) {
    uint32_t seen = atomic_load(&s_pending);
    if (seen == 0 || !read_pico_pmu_ready()) return;
    if (!ajie_prefs_auto_time()) { atomic_store(&s_pending, 0); return; }
    uint32_t t = seen;
    // 回调到现在已过去的秒数用本机时钟补上。/ Use the system clock, which SNTP just set, for the elapsed seconds.
    struct timeval now;
    gettimeofday(&now, NULL);
    if (now.tv_sec >= t) t = (uint32_t)now.tv_sec;
    uint8_t buf[4] = { (uint8_t)t, (uint8_t)(t >> 8), (uint8_t)(t >> 16), (uint8_t)(t >> 24) };
    if (read_pico_pmu_cmd(PMU_CMD_TIME_SYNC, buf, sizeof(buf)) == ESP_OK) {
        read_pico_pmu_cmd(PMU_CMD_TIME_GET, NULL, 0);
        ESP_LOGI(TAG, "PMU clock set from SNTP");
    }
    // 期间又来了新时间就留到下一轮。/ Keep a newer time that arrived meanwhile for the next tick.
    atomic_compare_exchange_strong(&s_pending, &seen, 0);
}
