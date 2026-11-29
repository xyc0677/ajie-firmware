/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 密码存储与校验。见 ajie_secure.h。/ AJie passcode storage and checks. See ajie_secure.h.
 */
#include "ajie_secure.h"

#include <string.h>

#include "ajie_user.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "psa/crypto.h"

#define TAG "ajie_secure"
#define NS "ajsec"
#define ROUNDS 1000
#define SALT_LEN 16
#define HASH_LEN 32

typedef struct {
    uint8_t ver;
    uint8_t len;
    uint8_t salt[SALT_LEN];
    uint8_t hash[HASH_LEN];
} rec_t;

static const char* const k_keys[] = { "boot", "parent", "recov" };
enum { K_RECOVERY = 2 };

static int8_t s_fails = -1;
static int64_t s_lock_until_ms;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static bool digits_ok(const char* s, int min, int max) {
    const int n = (int)strlen(s);
    if (n < min || n > max) return false;
    for (int i = 0; i < n; i++) if (s[i] < '0' || s[i] > '9') return false;
    return true;
}

// H = SHA-256 迭代：h0 = SHA256(salt || "AJie-PIN" || pin)，hi = SHA256(h(i-1) || salt)。
// H iterates: h0 = SHA256(salt || "AJie-PIN" || pin), hi = SHA256(h(i-1) || salt).
static bool derive(const uint8_t* salt, const char* pin, uint8_t* out) {
    if (psa_crypto_init() != PSA_SUCCESS) return false;
    uint8_t buf[SALT_LEN + 8 + AJ_RECOVERY_LEN + 1];
    const size_t pl = strlen(pin);
    if (pl > AJ_RECOVERY_LEN) return false;
    memcpy(buf, salt, SALT_LEN);
    memcpy(buf + SALT_LEN, "AJie-PIN", 8);
    memcpy(buf + SALT_LEN + 8, pin, pl);
    size_t olen = 0;
    if (psa_hash_compute(PSA_ALG_SHA_256, buf, SALT_LEN + 8 + pl, out, HASH_LEN, &olen) != PSA_SUCCESS) return false;
    uint8_t step[HASH_LEN + SALT_LEN];
    for (int i = 1; i < ROUNDS; i++) {
        memcpy(step, out, HASH_LEN);
        memcpy(step + HASH_LEN, salt, SALT_LEN);
        if (psa_hash_compute(PSA_ALG_SHA_256, step, sizeof(step), out, HASH_LEN, &olen) != PSA_SUCCESS) return false;
    }
    memset(buf, 0, sizeof(buf));
    return true;
}

static bool load_rec(int k, rec_t* r) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t n = sizeof(*r);
    bool ok = nvs_get_blob(h, k_keys[k], r, &n) == ESP_OK && n == sizeof(*r) && r->ver == 1;
    nvs_close(h);
    return ok;
}

static bool store(int k, const char* secret) {
    rec_t r = { .ver = 1, .len = (uint8_t)strlen(secret) };
    esp_fill_random(r.salt, sizeof(r.salt));
    if (!derive(r.salt, secret, r.hash)) return false;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_blob(h, k_keys[k], &r, sizeof(r)) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

static void erase(int k) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_key(h, k_keys[k]);
    nvs_commit(h);
    nvs_close(h);
}

// 常量时间比较。/ Constant-time compare.
static bool same(const uint8_t* a, const uint8_t* b) {
    uint8_t d = 0;
    for (int i = 0; i < HASH_LEN; i++) d |= a[i] ^ b[i];
    return d == 0;
}

/* ---- 错误计数 / Failure counter ---- */

static void fails_load(void) {
    if (s_fails >= 0) return;
    s_fails = 0;
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) { nvs_get_u8(h, "fails", &v); nvs_close(h); }
    s_fails = (int8_t)(v > 100 ? 100 : v);
    // 重启前已经错够次数：开机先锁一分钟，防止靠重启绕开。/ Already at the limit before a reboot: lock a minute at boot.
    if (s_fails >= AJ_PIN_TRIES) s_lock_until_ms = now_ms() + AJ_PIN_LOCK_S * 1000;
}

static void fails_put(int v) {
    s_fails = (int8_t)(v > 100 ? 100 : v);
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "fails", (uint8_t)s_fails);
    nvs_commit(h);
    nvs_close(h);
}

int ajie_pin_fails(void) { fails_load(); return s_fails; }

int ajie_pin_lock_left_s(void) {
    fails_load();
    const int64_t left = s_lock_until_ms - now_ms();
    return left > 0 ? (int)((left + 999) / 1000) : 0;
}

static aj_pin_result_t verdict(bool ok) {
    if (ok) { if (s_fails) fails_put(0); return AJ_PIN_OK; }
    fails_put(s_fails + 1);
    if (s_fails >= AJ_PIN_TRIES) s_lock_until_ms = now_ms() + AJ_PIN_LOCK_S * 1000;
    ESP_LOGW(TAG, "wrong passcode (%d)", s_fails);
    return s_fails >= AJ_PIN_TRIES ? AJ_PIN_LOCKED : AJ_PIN_WRONG;
}

/* ---- 对外 / Public ---- */

bool ajie_pin_is_set(aj_pin_slot_t slot) {
    rec_t r;
    return slot < AJ_PIN_SLOTS && load_rec(slot, &r);
}

bool ajie_pin_set(aj_pin_slot_t slot, const char* pin) {
    if (slot >= AJ_PIN_SLOTS || !pin || !digits_ok(pin, AJ_PIN_MIN, AJ_PIN_MAX)) return false;
    return store(slot, pin);
}

void ajie_pin_clear(aj_pin_slot_t slot) { if (slot < AJ_PIN_SLOTS) erase(slot); }

aj_pin_result_t ajie_pin_check(aj_pin_slot_t slot, const char* pin) {
    if (ajie_pin_lock_left_s() > 0) return AJ_PIN_LOCKED;
    rec_t r;
    if (slot >= AJ_PIN_SLOTS || !load_rec(slot, &r)) return AJ_PIN_OK;  // 没设密码 = 放行 / No passcode set = pass
    uint8_t h[HASH_LEN];
    const bool ok = pin && digits_ok(pin, AJ_PIN_MIN, AJ_PIN_MAX) && derive(r.salt, pin, h) && same(h, r.hash);
    return verdict(ok);
}

bool ajie_pin_new_recovery(char* out) {
    for (int i = 0; i < AJ_RECOVERY_LEN; i++) out[i] = (char)('0' + esp_random() % 10);
    out[AJ_RECOVERY_LEN] = 0;
    return store(K_RECOVERY, out);
}

bool ajie_pin_has_recovery(void) {
    rec_t r;
    return load_rec(K_RECOVERY, &r);
}

aj_pin_result_t ajie_pin_recover(const char* code) {
    if (ajie_pin_lock_left_s() > 0) return AJ_PIN_LOCKED;
    rec_t r;
    uint8_t h[HASH_LEN];
    const bool ok = code && load_rec(K_RECOVERY, &r) && digits_ok(code, AJ_RECOVERY_LEN, AJ_RECOVERY_LEN) &&
                    derive(r.salt, code, h) && same(h, r.hash);
    aj_pin_result_t v = verdict(ok);
    if (v != AJ_PIN_OK) return v;
    erase(AJ_PIN_BOOT);
    erase(AJ_PIN_PARENT);
    erase(K_RECOVERY);
    for (int i = 0; i < AJ_USER_MAX; i++) ajie_kid_set_on(i, false);
    ESP_LOGW(TAG, "passcodes cleared with the recovery code");
    return AJ_PIN_OK;
}
